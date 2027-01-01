<?php
/*
 * shaperclassgen_autorate.inc
 *
 * Autorate: passt die Bandbreite von Limitern laufend an die tatsaechlich
 * verfuegbare Leitungskapazitaet an. Signal ist der Anstieg der Ping-Zeit
 * (RTT) ueber die gelernte Grundlatenz unter Last.
 *
 *  - Latenz steigt und Richtung ist ausgelastet  -> Limiter auf knapp unter
 *    den gerade erreichten Durchsatz senken
 *  - Latenz normal und Richtung ausgelastet       -> Limiter langsam anheben
 *  - Leerlauf                                     -> langsam Richtung Basiswert
 *
 * Idee nach cake-autorate (OpenWrt), eigenstaendige Umsetzung fuer dummynet.
 * Licensed under the Apache License, Version 2.0
 */

require_once("/usr/local/pkg/shaperclassgen.inc");

define('SCG_AR_STATUS', '/var/run/scg_autorate.json');
define('SCG_AR_PID', '/var/run/scg_autorate.pid');
define('SCG_AR_RC', '/usr/local/etc/rc.d/scg_autorate.sh');
define('SCG_AR_RULES', '/tmp/rules.limiter');
define('SCG_AR_BASELINE', '/var/db/scg_autorate_baseline.json');
define('SCG_AR_PAUSE', '/var/run/scg_autorate.pause');
define('SCG_AR_LONG', '/var/db/scg_autorate_history.jsonl');   /* Minutenwerte fuer den Langzeitgraphen */
define('SCG_AR_LONG_HOURS', 48);
/* Exklusiver Speedtest: urspruengliche Limiter-Bandbreiten waehrend des Tests */
define('SCG_ST_SQUEEZE', '/var/run/scg_speedtest_squeeze.json');
define('SCG_ST_SQUEEZE_KBIT', 8);   /* Speedtest: Regelung pausiert bis Zeitstempel */
define('SCG_AR_LAT_MS', 200);       /* Latenz je Interface: ms zwischen zwei Pings eines Interfaces (5/s) */
define('SCG_AR_LAT_ACT_S', 300);    /* s: Interface gilt als Nutzer eines Gateways, solange es so lange zuletzt Verkehr durch dessen Queues hatte (Issue #24) */
define('SCG_AR_LAT_ACT_BPS', 15000); /* Byte/s durch die Queues eines Interfaces, ab denen es als aktiv gilt (Proben selbst ~1 KB/s) */
define('SCG_AR_LAT_ROTATE', 300);   /* s: neue ICMP-ID je Interface, damit ein alter State ohne Queue nicht bleibt */
/* ICMP-Timestamp-Reflektoren (Liste: github.com/tievolu/timestamp-reflectors, wird nicht mitgeliefert) */
define('SCG_AR_TS_URL', 'https://raw.githubusercontent.com/tievolu/timestamp-reflectors/main/reflectors.csv');
define('SCG_AR_TS_TRACE', 'https://speed.cloudflare.com/cdn-cgi/trace');
define('SCG_AR_CURL', '/usr/local/bin/curl');
define('SCG_AR_TS_CAND', '/var/db/scg_ts_candidates.json');   /* gefilterte Kandidaten des Landes */
define('SCG_AR_TS_SEL', '/var/db/scg_ts_reflectors.json');    /* Auswahl: gewaehlte Reflektoren und Ersatz */
define('SCG_AR_TS_LOCK', '/var/run/scg_ts_select.lock');
define('SCG_AR_TS_CAND_AGE', 7 * 86400);   /* Liste woechentlich neu laden */
define('SCG_AR_TS_SEL_AGE', 86400);        /* Auswahl taeglich neu testen */
define('SCG_AR_TS_COUNT', 4);              /* so viele Reflektoren gleichzeitig */
define('SCG_AR_TS_PROBE', 100);            /* so viele Kandidaten je Auswahl testen */
define('SCG_AR_TS_DAY', 86400000);         /* ms je Tag: Timestamps laufen um Mitternacht UTC ueber */
define('SCG_AR_TIMEOUT_MS', 4000);  /* Ping ohne Antwort nach dieser Zeit = Verlust (Upload-Stau erreicht ueber 2 s) */
define('SCG_AR_BLIND', 5);         /* s ohne Antwort eines Regel-Ziels: blind, Limits nicht anheben und nichts lernen */
define('SCG_AR_DIR_HOLD', 10);      /* s: letzte bekannte Stau-Richtung gilt weiter, wenn Timestamp-Antworten fehlen */

/* ------------------------------------------------------------------ */
/* Einstellungen                                                       */
/* ------------------------------------------------------------------ */

function scg_ar_defaults() {
	return array(
		'enable' => false,
		'down' => array('pipe' => '', 'min' => '', 'base' => '', 'max' => ''),
		'up' => array('pipe' => '', 'min' => '', 'base' => '', 'max' => ''),
		'reflectors' => '1.1.1.1 9.9.9.9 8.8.8.8',
		'interval' => 200,      /* ms zwischen Pings je Ziel */
		'threshold' => 30,      /* ms Anstieg ueber Grundlatenz = Stau */
		'decfactor' => 0.9,     /* bei Stau: neue Rate = erreichter Durchsatz * Faktor */
		'incstep' => 2,         /* % Anhebung je Takt bei freier Leitung */
		'tick' => 500,          /* ms Regeltakt */
		'wanif' => '',          /* Durchsatz messen an: '' = automatisch (erstes WAN), 'limiter' = Limiter-Zaehler, sonst Interface */
		'learnbase' => true,    /* Basis lernen: Leerlauf-Ziel und Startwert = zuletzt stabil laufende Rate */
		'idlemode' => '',       /* ruhige Leitung: 'learned' (langsam ueber die gelernte Basis), 'base' / 'limiter' (schnell); '' = aus learnbase (Issue #26) */
		'monitor' => true,      /* Latenz auch messen, wenn Autorate aus ist (fuer Limiter Live) */
		'aqmfix' => true,       /* Issue #52: CoDel nach Limiter-Reloads unter Last automatisch reparieren */
		'pingmode' => 'echo',   /* 'echo' = RTT, 'ts' = ICMP-Timestamp: Verzoegerung je Richtung */
		'ts_country' => '',     /* Land der Reflektoren (ISO, 2 Buchstaben), '' = automatisch */
		'ts_manual' => '',      /* feste Reflektoren statt automatischer Auswahl */
		/*
		 * Failover: geht die Standardroute ueber ein anderes WAN (Gateway-Gruppe),
		 * regelt Autorate dieselben Limiter mit diesen Werten (Mbit/s). Leer =
		 * Regelung pausiert, solange die Ersatzleitung aktiv ist.
		 */
		'bk' => array('down' => array('min' => '', 'base' => '', 'max' => ''), 'up' => array('min' => '', 'base' => '', 'max' => '')),
		/*
		 * Modus "gateway" (0.7.0): Profil je Gateway mit eigenem Limiter-Paar:
		 * Gateway => array('enable' => bool, 'down' => array(min, base, max), 'up' => ...) in Mbit/s.
		 * Fehlende Eintraege fuellt scg_ar_gw_profiles() vor.
		 */
		'gw' => array(),
	);
}

/* Ein Profil je Gateway in die feste Form bringen */
function scg_ar_gw_norm($c) {
	$c = is_array($c) ? $c : array();
	$out = array('enable' => !empty($c['enable']));
	foreach (array('down', 'up') as $d) {
		$v = (isset($c[$d]) && is_array($c[$d])) ? $c[$d] : array();
		foreach (array('min', 'base', 'max') as $k) {
			$out[$d][$k] = trim((string)($v[$k] ?? ''));
		}
	}
	return $out;
}

function scg_ar_settings() {
	$d = scg_ar_defaults();
	$s = scg_load_settings();
	$a = (isset($s['autorate']) && is_array($s['autorate'])) ? $s['autorate'] : array();
	foreach ($d as $k => $v) {
		if ($k === 'gw') {
			foreach ((isset($a['gw']) && is_array($a['gw'])) ? $a['gw'] : array() as $gw => $c) {
				$d['gw'][(string)$gw] = scg_ar_gw_norm($c);
			}
		} elseif ($k === 'bk') {
			foreach (array('down', 'up') as $dir) {
				$d['bk'][$dir] = array_merge($v[$dir], (isset($a['bk'][$dir]) && is_array($a['bk'][$dir])) ? $a['bk'][$dir] : array());
			}
		} elseif (is_array($v)) {
			$d[$k] = array_merge($v, (isset($a[$k]) && is_array($a[$k])) ? $a[$k] : array());
		} elseif (array_key_exists($k, $a)) {
			$d[$k] = $a[$k];
		}
	}
	return $d;
}

/*
 * Wohin eine ruhige Leitung zurueckkehrt (Issue #26): 'learned' = gelernte
 * Basis, langsam zur Basis; 'base' = schnell zur Basis (wie cake-autorate);
 * 'limiter' = schnell zur Bandbreite des Limiters. Alte Einstellungen ohne
 * idlemode folgen learnbase.
 */
function scg_ar_idlemode($cfg) {
	$m = (string)($cfg['idlemode'] ?? '');
	if (!in_array($m, array('learned', 'base', 'limiter'), true)) {
		$m = !empty($cfg['learnbase']) ? 'learned' : 'base';
	}
	if ($m === 'learned' && empty($cfg['learnbase'])) {
		$m = 'base';
	}
	return $m;
}

/* Modus "Queues pro Gateway" aktiv? ($s = Paket-Einstellungen, sonst geladen) */
function scg_ar_gwmode($s = null) {
	$s = $s ?? scg_load_settings();
	return ($s['mode'] ?? 'single') === 'gateway';
}

/*
 * Autorate-Profile im Modus "gateway": ein Eintrag je Gateway mit eigenem
 * Limiter-Paar (scg_gw_pairs; Gateways mit 'follow' haben keins).
 * Gateway => array('enable', 'down' => array(min, base, max), 'up' => ...,
 *   'pair' => Nummer, 'pipes' => array('down' => Limiter, 'up' => Limiter),
 *   'cap' => bool, 'if', 'real', 'descr', 'stored' => bool).
 * Ohne gespeichertes Profil: Werte der bisherigen Einstellung, wenn dasselbe
 * Limiter-Paar geregelt wurde (Umstieg von "single"), sonst leer und aus.
 */
function scg_ar_gw_profiles($a, $s = null) {
	$s = $s ?? scg_load_settings();
	$gws = scg_gateways();
	$out = array();
	foreach (scg_gw_pairs($s) as $n => $p) {
		foreach ($p['gws'] as $gw) {
			if (isset($a['gw'][$gw])) {
				$e = scg_ar_gw_norm($a['gw'][$gw]);
				$e['stored'] = true;
			} else {
				$e = scg_ar_gw_norm(array());
				foreach (array('down', 'up') as $d) {
					if (($a[$d]['pipe'] ?? '') !== '' && $a[$d]['pipe'] === $p[$d]) {
						foreach (array('min', 'base', 'max') as $k) {
							$e[$d][$k] = trim((string)($a[$d][$k] ?? ''));
						}
						$e['enable'] = true;
					}
				}
				$e['stored'] = false;
			}
			/* Maximum = Bandbreite des Limiters (Firewall > Traffic Shaper > Limiters), nicht eintragbar */
			foreach (array('down', 'up') as $d) {
				$mb = scg_ar_pipe_cfg_mbit($p[$d]);
				$e[$d]['max'] = $mb > 0 ? scg_ar_mbit_str($mb) : '';
			}
			$g = $gws[$gw] ?? array();
			$out[$gw] = $e + array('pair' => $n, 'pipes' => array('down' => $p['down'], 'up' => $p['up']),
				'cap' => scg_gw_cap($s, $gw), 'if' => $g['if'] ?? '', 'real' => $g['real'] ?? '', 'descr' => $g['descr'] ?? '');
		}
	}
	return $out;
}

/*
 * Modus "gateway" (Issue #22): Welche Gateways bekommen einen eigenen
 * Autorate-Prozess? Einer je Limiter-Paar, dessen Profil eingeschaltet ist
 * und gueltige Werte hat. Teilen sich mehrere Gateways ein Paar, regelt das
 * erste Gateway des Paars mit eingeschaltetem Profil; 'gws' nennt alle
 * Gateways des Paars (Durchsatz = Summe ihrer Interfaces).
 * Liefert Gateway => Profil (wie scg_ar_gw_profiles) + 'gws' => array(Namen).
 */
function scg_ar_gw_controllers($a, $s = null) {
	$s = $s ?? scg_load_settings();
	$prof = scg_ar_gw_profiles($a, $s);
	$out = array();
	foreach (scg_gw_pairs($s) as $n => $p) {
		foreach ($p['gws'] as $gw) {
			$e = $prof[$gw] ?? null;
			if ($e === null || empty($e['enable'])) {
				continue;
			}
			if (scg_ar_vals_kbit($e['down']) === null && scg_ar_vals_kbit($e['up']) === null) {
				continue;
			}
			$out[$gw] = $e + array('gws' => array_values($p['gws']));
			break;
		}
	}
	return $out;
}

/* Werte einer Richtung (Mbit/s-Texte) in kbit/s oder null, wenn nicht vollstaendig und gueltig */
function scg_ar_vals_kbit($c) {
	foreach (array('min', 'base', 'max') as $k) {
		if (!is_numeric($c[$k] ?? '') || floatval($c[$k]) <= 0) {
			return null;
		}
	}
	if (!(floatval($c['min']) <= floatval($c['base']) && floatval($c['base']) <= floatval($c['max']))) {
		return null;
	}
	return array('min' => floatval($c['min']) * 1000, 'base' => floatval($c['base']) * 1000, 'max' => floatval($c['max']) * 1000);
}

/*
 * Aktives Gateway im Modus "gateway": das Gateway, ueber dessen Interface die
 * Standardroute laeuft ($defif = echtes Interface); folgt es einer Gruppe
 * oder passt keins (z. B. VPN-Tunnel als Standardroute), das aktive Mitglied
 * der Standard-Gateway-Gruppe bzw. das Standard-Gateway. Bevorzugt Gateways
 * mit eigenem Limiter-Paar. Liefert den Namen oder null.
 */
function scg_ar_gw_active($s, $defif, $status = null) {
	$gws = scg_gateways();
	$pairs = array();
	foreach (scg_gw_pairs($s) as $p) {
		foreach ($p['gws'] as $gw) {
			$pairs[$gw] = true;
		}
	}
	$hit = array();
	if ($defif !== null) {
		foreach ($gws as $name => $g) {
			if ($g['real'] === $defif) {
				$hit[] = $name;
			}
		}
	}
	usort($hit, function ($x, $y) use ($pairs, $gws) {
		return (isset($pairs[$y]) <=> isset($pairs[$x])) ?: (!empty($gws[$y]['default']) <=> !empty($gws[$x]['default']));
	});
	$groups = null;
	foreach ($hit as $name) {
		if (isset($pairs[$name])) {
			return $name;
		}
		$f = (string)($s['gw'][$name]['follow'] ?? '');
		if ($f !== '') {
			$m = scg_gw_group_active($f, $status);
			if ($m !== null) {
				return $m;
			}
		}
	}
	/* Standard-Gateway (System > Routing), auch eine Gruppe */
	$def = (string)scg_cfg_get('gateways/defaultgw4', '');
	if ($def !== '' && isset(scg_gateway_groups()[$def])) {
		$m = scg_gw_group_active($def, $status);
		if ($m !== null) {
			return $m;
		}
	} elseif ($def !== '' && isset($gws[$def])) {
		return $def;
	}
	foreach ($gws as $name => $g) {
		if (!empty($g['default'])) {
			return $name;
		}
	}
	return $hit ? $hit[0] : null;
}

/*
 * Datenvolumen: Leitung im Leerlauf? $rates = Richtung => array(kbit/s, Limit kbit/s oder null).
 * Leerlauf = jede Richtung unter 2 % des Limits und unter 0,5 Mbit/s. Ohne Messwerte: nein.
 */
function scg_ar_cap_idle($rates) {
	if (!$rates) {
		return false;
	}
	foreach ($rates as $r) {
		$kbit = floatval($r[0]);
		$lim = $r[1] ?? null;
		if ($kbit >= 500 || ($lim !== null && $lim > 0 && $kbit >= 0.02 * $lim)) {
			return false;
		}
	}
	return true;
}

/*
 * Pings schlafen lassen (Gateway mit Datenvolumen)? Schlafen nach $secs s
 * Leerlauf, aufwachen sofort, sobald Verkehr da ist. Liefert array(schlaeft, Leerlauf seit).
 */
function scg_ar_cap_sleep($sleeping, $idleSince, $now, $rates, $secs = 30) {
	if (!scg_ar_cap_idle($rates)) {
		return array(false, null);
	}
	$idleSince = $idleSince ?? $now;
	return array($sleeping || ($now - $idleSince) >= $secs, $idleSince);
}

/* Mbit/s als kurzer Text: 10, 0.5, 22.5 */
function scg_ar_mbit_str($mb) {
	return rtrim(rtrim(sprintf('%.3f', floatval($mb)), '0'), '.');
}

/* Konfigurierte Bandbreite eines Limiters in Mbit/s (erste Bandbreitenzeile) */
function scg_ar_pipe_cfg_mbit($name) {
	foreach ((array)scg_cfg_get('dnshaper/queue', array()) as $p) {
		if (!is_array($p) || ($p['name'] ?? '') !== $name) {
			continue;
		}
		$it = $p['bandwidth']['item'][0] ?? null;
		if (!$it) {
			return 0;
		}
		$f = array('b' => 0.000001, 'Kb' => 0.001, 'Mb' => 1, 'Gb' => 1000);
		return floatval($it['bw']) * ($f[$it['bwscale'] ?? 'Mb'] ?? 1);
	}
	return 0;
}

function scg_ar_validate($a, &$errors, $s = null) {
	$pipes = scg_pipes();
	$any = false;
	$gwmode = scg_ar_gwmode($s);
	if ($gwmode) {
		scg_ar_validate_gw($a, $errors, $s);
	}
	foreach (array('down' => 'Download', 'up' => 'Upload') as $d => $lbl) {
		$c = $a[$d];
		if ($gwmode || $c['pipe'] === '') {
			/* Modus "gateway": Limiter kommen aus den Gateway-Profilen */
			continue;
		}
		$any = true;
		if (!isset($pipes[$c['pipe']])) {
			$errors[] = scg_t('%s: limiter "%s" does not exist.', $lbl, $c['pipe']);
			continue;
		}
		foreach (array('min', 'base', 'max') as $k) {
			if (!is_numeric($c[$k]) || floatval($c[$k]) <= 0) {
				$errors[] = scg_t('%s: %s must be a positive number (Mbit/s).', $lbl, $k);
			}
		}
		if (is_numeric($c['min']) && is_numeric($c['base']) && is_numeric($c['max']) &&
		    !(floatval($c['min']) <= floatval($c['base']) && floatval($c['base']) <= floatval($c['max']))) {
			$errors[] = scg_t('%s: minimum <= base <= maximum must hold.', $lbl);
		}
	}
	$wif = $a['wanif'] ?? '';
	if ($wif !== '' && $wif !== 'limiter' && !isset(get_configured_interface_with_descr()[$wif])) {
		$errors[] = scg_t('Measurement interface "%s" does not exist.', $wif);
	}
	if (!$gwmode && !empty($a['down']['pipe']) && $a['down']['pipe'] === $a['up']['pipe']) {
		$errors[] = scg_t('Download and upload must not use the same limiter.');
	}
	if (!$gwmode && !empty($a['enable']) && !$any) {
		$errors[] = scg_t('At least one direction needs a limiter.');
	}
	$refl = preg_split('/[\s,]+/', trim($a['reflectors']));
	if (empty($refl) || $refl[0] === '') {
		$errors[] = scg_t('Specify at least one ping target.');
	}
	foreach ($refl as $r) {
		if ($r !== '' && !filter_var($r, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4)) {
			$errors[] = scg_t('Ping target "%s" is not an IPv4 address.', $r);
		}
	}
	foreach ($gwmode ? array() : array('down' => 'Download', 'up' => 'Upload') as $d => $lbl) {
		$c = $a['bk'][$d] ?? array();
		$set = array_filter(array($c['min'] ?? '', $c['base'] ?? '', $c['max'] ?? ''), function ($v) { return trim((string)$v) !== ''; });
		if (!$set) {
			continue;
		}
		if (count($set) < 3 || !is_numeric($c['min']) || !is_numeric($c['base']) || !is_numeric($c['max']) || floatval($c['min']) <= 0 ||
		    !(floatval($c['min']) <= floatval($c['base']) && floatval($c['base']) <= floatval($c['max']))) {
			$errors[] = scg_t('Backup line, %s: enter minimum, base and maximum (Mbit/s, minimum <= base <= maximum) or leave all three empty.', $lbl);
		}
	}
	if (!in_array($a['pingmode'] ?? 'echo', array('echo', 'ts'), true)) {
		$errors[] = scg_t('Unknown ping type.');
	}
	if (($a['ts_country'] ?? '') !== '' && !preg_match('/^[A-Za-z]{2}$/', $a['ts_country'])) {
		$errors[] = scg_t('Country must be a two-letter code (e.g. NL) or empty.');
	}
	foreach (scg_ar_iplist($a['ts_manual'] ?? '') as $r) {
		if (!filter_var($r, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4)) {
			$errors[] = scg_t('Reflector "%s" is not an IPv4 address.', $r);
		}
	}
	$num = array('interval' => array(50, 2000), 'threshold' => array(5, 500), 'decfactor' => array(0.5, 0.99),
		'incstep' => array(0.2, 20), 'tick' => array(200, 2000));
	foreach ($num as $k => $r) {
		if (!is_numeric($a[$k]) || $a[$k] < $r[0] || $a[$k] > $r[1]) {
			$errors[] = scg_t('Value "%s" must be between %s and %s.', $k, $r[0], $r[1]);
		}
	}
}

/*
 * Profile je Gateway (Modus "gateway"): je Richtung Minimum, Basis und
 * Maximum (positiv, Minimum <= Basis <= Maximum) oder alle drei leer; ein
 * eingeschaltetes Profil braucht mindestens eine Richtung; mit Autorate an
 * mindestens ein eingeschaltetes Profil.
 */
function scg_ar_validate_gw($a, &$errors, $s = null) {
	$on = 0;
	foreach ((array)($a['gw'] ?? array()) as $gw => $c) {
		$c = scg_ar_gw_norm($c);
		$dirs = 0;
		foreach (array('down' => 'Download', 'up' => 'Upload') as $d => $lbl) {
			$set = array_filter($c[$d], function ($v) { return $v !== ''; });
			if (!$set) {
				continue;
			}
			if (count($set) < 3 || scg_ar_vals_kbit($c[$d]) === null) {
				if (($c[$d]['max'] ?? '') === '') {
					$errors[] = scg_t('%s, %s: the limiter has no bandwidth; set it under Firewall > Traffic Shaper > Limiters.', $gw, $lbl);
				} else {
					$errors[] = scg_t('%s, %s: enter minimum and base (Mbit/s, minimum <= base <= %s, the bandwidth of the limiter) or leave both empty.', $gw, $lbl, $c[$d]['max']);
				}
				continue;
			}
			$dirs++;
		}
		if ($c['enable'] && !$dirs) {
			$errors[] = scg_t('%s: Autorate is switched on for this gateway, but no values are entered.', $gw);
		}
		$on += ($c['enable'] && $dirs) ? 1 : 0;
	}
	if (!empty($a['enable']) && !$on) {
		$errors[] = scg_t('Switch Autorate on for at least one gateway.');
	}
}

/* Liste von IP-Adressen aus einem Eingabefeld */
function scg_ar_iplist($str) {
	$out = array();
	foreach (preg_split('/[\s,;]+/', trim((string)$str)) as $ip) {
		if ($ip !== '') {
			$out[] = $ip;
		}
	}
	return array_values(array_unique($out));
}

/* Anzeigetexte der Autorate-Zustaende */
function scg_ar_state_texts() {
	$t = array(
		'start' => 'starting',
		'no_limiter' => 'no limiter',
		'decrease' => 'decreasing',
		'decrease_low' => 'decreasing (line below limit)',
		'bloat_wait' => 'congestion, waiting',
		'bloat_min' => 'congestion, minimum reached',
		'bloat_idle' => 'congestion without own load',
		'bloat_lowload' => 'congestion, direction hardly loaded',
		'bloat_other' => 'congestion in the other direction',
		'bloat_unclear' => 'short spike, no direction clearly congested',
		'increase' => 'increasing',
		'max' => 'maximum',
		'hold' => 'holding',
		'idle' => 'idle',
		'monitor' => 'measuring only',
		'paused' => 'paused (speed test running)',
		'failover' => 'paused (backup line active, no backup values)',
		'gw_off' => 'not controlled on this gateway',
		'gw_down' => 'gateway down, limit at base',
		'no_answer' => 'no ping answers, limit at the idle value',
	);
	foreach ($t as $k => $v) {
		$t[$k] = scg_t($v);
	}
	return $t;
}

function scg_ar_state_text($code) {
	$t = scg_ar_state_texts();
	return $t[$code] ?? $code;
}

/* Interface, an dem Autorate den Durchsatz misst: array(if, real, descr) oder null */
function scg_ar_wan($a) {
	if (($a['wanif'] ?? '') === 'limiter') {
		return null;
	}
	$list = get_configured_interface_with_descr();
	if (($a['wanif'] ?? '') !== '' && isset($list[$a['wanif']])) {
		return array($a['wanif'], scg_if_real($a['wanif']), $list[$a['wanif']]);
	}
	/* automatisch: erstes physisches WAN, keine VPN-Tunnel (die laufen ueber das WAN) */
	foreach ($list as $if => $descr) {
		$real = scg_if_real($if);
		if (scg_if_kind($if, $real) === 'wan') {
			return array($if, $real, $descr);
		}
	}
	return null;
}

/* ------------------------------------------------------------------ */
/* dnctl                                                               */
/* ------------------------------------------------------------------ */

/* Originalzeile "pipe N config ..." aus den von pfSense erzeugten Regeln */
function scg_ar_pipe_line($num) {
	$rules = @file_get_contents(SCG_AR_RULES);
	if ($rules !== false && preg_match('/^pipe ' . intval($num) . ' config.*$/m', $rules, $m)) {
		return trim($m[0]);
	}
	return null;
}

function scg_ar_dnctl_args($line) {
	$out = array();
	foreach (preg_split('/\s+/', trim($line)) as $t) {
		$out[] = escapeshellarg($t);
	}
	return implode(' ', $out);
}

/* Setzt die Bandbreite eines laufenden Limiters, alle anderen Parameter bleiben */
function scg_ar_set_bw($num, $kbit) {
	$kbit = max(1, (int)round($kbit));
	$line = scg_ar_pipe_line($num);
	if ($line === null) {
		$line = "pipe " . intval($num) . " config bw {$kbit}Kb";
	} elseif (preg_match('/\sbw\s+\S+/', $line)) {
		$line = preg_replace('/\sbw\s+\S+/', " bw {$kbit}Kb", $line, 1);
	} else {
		$line .= " bw {$kbit}Kb";
	}
	exec('/sbin/dnctl ' . scg_ar_dnctl_args($line) . ' 2>&1', $o, $rc);
	return $rc == 0;
}

/*
 * Exklusiver Speedtest: alle Limiter auf wenige kbit/s drosseln, damit der
 * Test die Leitung fuer sich hat. Die laufenden Bandbreiten werden vorher
 * gesichert. Wirkt sofort auch auf bestehende Verbindungen; Verkehr, der
 * nicht durch Limiter laeuft, ist nicht betroffen.
 */
function scg_st_squeeze($until) {
	$o = array();
	exec('/sbin/dnctl pipe show 2>/dev/null', $o);
	$save = array();
	foreach (scg_dn_parse_pipes($o) as $num => $p) {
		if ($p['bw'] > 0) {
			$save[$num] = (int)round($p['bw'] / 1000);
		}
	}
	if (!$save) {
		return 0;
	}
	@file_put_contents(SCG_ST_SQUEEZE, json_encode(array('until' => (int)$until, 'pipes' => $save)));
	foreach ($save as $num => $kbit) {
		scg_ar_set_bw($num, SCG_ST_SQUEEZE_KBIT);
	}
	return count($save);
}

/* Gedrosselte Limiter zuruecksetzen (nach dem Test, beim Abbruch oder durch den Dienst nach Ablauf) */
function scg_st_unsqueeze() {
	$j = json_decode((string)@file_get_contents(SCG_ST_SQUEEZE), true);
	if (!is_array($j)) {
		return;
	}
	foreach ((array)($j['pipes'] ?? array()) as $num => $kbit) {
		scg_ar_set_bw((int)$num, (int)$kbit);
	}
	@unlink(SCG_ST_SQUEEZE);
}

/* Stellt die konfigurierte Bandbreite der verwalteten Limiter wieder her (Modus "gateway": alle Paare) */
function scg_ar_restore() {
	$a = scg_ar_settings();
	$names = array();
	if (scg_ar_gwmode()) {
		foreach (scg_gw_pairs(scg_load_settings()) as $p) {
			$names[] = $p['down'];
			$names[] = $p['up'];
		}
	} else {
		foreach (array('down', 'up') as $d) {
			if ($a[$d]['pipe'] !== '') {
				$names[] = $a[$d]['pipe'];
			}
		}
	}
	scg_ar_restore_pipes($names);
}

/* Konfigurierte Bandbreite (Zeile aus den pfSense-Regeln) fuer diese Limiter-Namen wieder setzen */
function scg_ar_restore_pipes($names) {
	if (!$names) {
		return;
	}
	list($pname) = scg_dn_names();
	$want = array_flip(array_values($names));
	foreach ($pname as $num => $p) {
		if (isset($want[$p['name']])) {
			$line = scg_ar_pipe_line($num);
			if ($line !== null) {
				exec('/sbin/dnctl ' . scg_ar_dnctl_args($line) . ' 2>&1');
			}
		}
	}
}

/* ------------------------------------------------------------------ */
/* Dienst                                                              */
/* ------------------------------------------------------------------ */

function scg_ar_running() {
	$pid = intval(@file_get_contents(SCG_AR_PID));
	if ($pid <= 0) {
		return false;
	}
	exec('/bin/kill -0 ' . $pid . ' 2>/dev/null', $o, $rc);
	return $rc == 0;
}

function scg_ar_service($action) {
	if (!file_exists(SCG_AR_RC)) {
		return;
	}
	/* Ausgabe verwerfen: ein offener Ausgabekanal wuerde den Aufrufer blockieren */
	mwexec('/bin/sh ' . SCG_AR_RC . ' ' . escapeshellarg($action) . ' >/dev/null 2>&1 </dev/null');
}

/*
 * Datei je Gateway (Modus "gateway", ein Prozess je Gateway): Name vor der
 * Endung, z. B. /var/run/scg_autorate_GW_LTE.json. $gw null/'' = gemeinsame Datei.
 */
function scg_ar_gw_path($file, $gw) {
	if ($gw === null || $gw === '') {
		return $file;
	}
	$san = substr(preg_replace('/[^A-Za-z0-9_.-]/', '_', (string)$gw), 0, 64);
	return preg_replace('/(\.[a-z]+)$/', '_' . $san . '$1', $file);
}

/*
 * Status, wenn der Dienst ihn in den letzten 5 s geschrieben hat. Modus
 * "gateway": der Elternprozess schreibt hier den Status des Gateways mit der
 * Standardroute ('primary') plus 'gws' => Gateway => Status jedes Prozesses.
 */
function scg_ar_status($gw = null) {
	$f = scg_ar_gw_path(SCG_AR_STATUS, $gw);
	clearstatcache(true, $f);
	if (!file_exists($f) || filemtime($f) < time() - 5) {
		return null;
	}
	$j = json_decode(@file_get_contents($f), true);
	return is_array($j) ? $j : null;
}

/* ------------------------------------------------------------------ */
/* Modus "gateway": ein Prozess je Gateway (Issue #22)                 */
/* ------------------------------------------------------------------ */

/*
 * Zustand eines Gateway-Prozesses ('gwstate', Anzeige):
 *  paused   Speedtest laeuft
 *  control  traegt Verkehr (auch wenn pfSense es als down meldet)
 *  idle     online, kein Verkehr: Pings laufen, Limits gehen zur Basis
 *  sleeping Datenvolumen, Leitung frei: keine Pings
 *  down     nicht online und kein Verkehr, oder keine IPv4-Adresse am
 *           Interface: Limits auf der Basis
 * $idle = scg_ar_cap_idle der Leitung (ohne Messwerte false = Verkehr).
 */
function scg_ar_gw_state($paused, $addr, $online, $idle, $sleeping) {
	if ($paused) {
		return 'paused';
	}
	if ($addr === null || $addr === '' || $addr === false) {
		return 'down';
	}
	if (!$idle) {
		return 'control';
	}
	if (!$online) {
		return 'down';
	}
	return $sleeping ? 'sleeping' : 'idle';
}

/* Online, wenn pfSense mindestens ein Gateway des Paars nicht als down meldet ($status = scg_gw_status()) */
function scg_ar_gw_online($gws, $status) {
	foreach ((array)$gws as $gw) {
		if (($status[$gw] ?? 'unknown') !== 'down') {
			return true;
		}
	}
	return false;
}

/* Brauchbare IPv4-Adresse (nicht 0.0.0.0, nicht link-local) oder null */
function scg_ar_ipv4_ok($ip) {
	$ip = trim((string)$ip);
	if (!filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4) || $ip === '0.0.0.0' || strpos($ip, '169.254.') === 0) {
		return null;
	}
	return $ip;
}

/* Erste IPv4-Adresse aus der Ausgabe von "ifconfig <if>" */
function scg_ar_ifconfig_ipv4($lines) {
	foreach ((array)$lines as $l) {
		if (preg_match('/^\s*inet\s+(\d+\.\d+\.\d+\.\d+)(\s|$)/', $l, $m) && ($ip = scg_ar_ipv4_ok($m[1])) !== null) {
			return $ip;
		}
	}
	return null;
}

/* IPv4-Adresse eines echten Interfaces (Absender der Pings eines Gateways) oder null */
function scg_ar_if_ipv4($real) {
	if ($real === null || $real === '') {
		return null;
	}
	if (function_exists('find_interface_ip')) {
		$ip = scg_ar_ipv4_ok(@find_interface_ip($real, true));
		if ($ip !== null) {
			return $ip;
		}
	}
	$o = array();
	exec('/sbin/ifconfig ' . escapeshellarg($real) . ' 2>/dev/null', $o);
	return scg_ar_ifconfig_ipv4($o);
}

/*
 * Eintrag eines Gateway-Prozesses: array('prof' => Profil (scg_ar_gw_profiles)
 * oder null, 'gws' => Gateways des Limiter-Paars).
 */
function scg_ar_gw_child_entry($a, $s, $gw) {
	$c = scg_ar_gw_controllers($a, $s);
	if (isset($c[$gw])) {
		return array('prof' => $c[$gw], 'gws' => $c[$gw]['gws']);
	}
	$prof = scg_ar_gw_profiles($a, $s)[$gw] ?? null;
	$gws = array((string)$gw);
	foreach (scg_gw_pairs($s) as $p) {
		if (in_array($gw, $p['gws'], true)) {
			$gws = array_values($p['gws']);
		}
	}
	return array('prof' => $prof, 'gws' => $gws);
}

/*
 * Prozesse im Modus "gateway": Gateway => Eintrag (scg_ar_gw_child_entry),
 * einer je scg_ar_gw_controllers() in Paar-Reihenfolge. Regelt keiner, soll
 * aber gemessen werden (monitor), misst ein Prozess das Gateway $primaryGw
 * (Standardroute) nur.
 */
function scg_ar_gw_children($a, $s, $primaryGw = null) {
	$out = array();
	foreach (scg_ar_gw_controllers($a, $s) as $gw => $p) {
		$out[$gw] = array('prof' => $p, 'gws' => $p['gws']);
	}
	if (!$out && !empty($a['monitor']) && $primaryGw !== null && isset(scg_gateways()[$primaryGw])) {
		$out[$primaryGw] = scg_ar_gw_child_entry($a, $s, $primaryGw);
	}
	return $out;
}

/*
 * Primaerer Prozess: der, dessen Paar das Gateway der Standardroute enthaelt
 * (scg_ar_gw_active: Interface der Standardroute, gefolgte Gruppe, Standard-
 * Gateway). $children = Gateway => Eintrag. Liefert den Namen oder null.
 */
function scg_ar_gw_primary($children, $s, $defif, $status = null) {
	$act = scg_ar_gw_active($s, $defif, $status);
	if ($act === null) {
		return null;
	}
	if (isset($children[$act])) {
		return $act;
	}
	foreach ($children as $gw => $c) {
		if (in_array($act, (array)($c['gws'] ?? array()), true)) {
			return (string)$gw;
		}
	}
	return null;
}

/*
 * Gedaechtnis eines Gateway-Prozesses aus der gemeinsamen Datei (erster Start
 * nach dem Umstieg): gelernte Basis (learned_gw) und Grundlatenzen der
 * Leitung (refl_line['gw:<name>']) dieses Gateways. Eine alte Datei ohne
 * Grundlatenzen je Leitung liefert keine gelernte Basis (wie SCGAutorate).
 */
function scg_ar_gw_mem_migrate($shared, $gw) {
	$out = array('refl' => array(), 'tsup' => array(), 'learned_gw' => array(), 'refl_line' => array());
	if (!is_array($shared)) {
		return $out;
	}
	$line = $shared['refl_line']['gw:' . $gw] ?? null;
	if (is_array($line)) {
		$out['refl_line']['gw:' . $gw] = $line;
	}
	$lg = $shared['learned_gw'][$gw] ?? null;
	if (isset($shared['refl_line']) && is_array($lg)) {
		$out['learned_gw'][$gw] = $lg;
	}
	return $out;
}

/* Gedaechtnis lesen (hoechstens 7 Tage alt); $gw = Datei eines Gateway-Prozesses, ohne eigene Datei aus der gemeinsamen uebernommen */
function scg_ar_mem_load($gw = null) {
	$read = function ($f) {
		clearstatcache(true, $f);
		if (file_exists($f) && filemtime($f) > time() - 7 * 86400) {
			$j = json_decode((string)@file_get_contents($f), true);
			return is_array($j) ? $j : array();
		}
		return null;
	};
	if ($gw === null || $gw === '') {
		return $read(SCG_AR_BASELINE) ?? array();
	}
	$own = scg_ar_gw_path(SCG_AR_BASELINE, $gw);
	if (file_exists($own)) {
		return $read($own) ?? array();
	}
	return scg_ar_gw_mem_migrate($read(SCG_AR_BASELINE), $gw);
}

/*
 * Hauptstatus im Modus "gateway" (Elternprozess): Kopie des Status des
 * primaeren Gateways (Seiten lesen die oberen Schluessel weiter, z. B. die
 * Latenz je Interface). 'gws' und 'primary' werden ueberschrieben (im Status
 * eines Prozesses sind sie Namensliste bzw. bool): 'gws' => Gateway =>
 * Status jedes Prozesses ($stats in Paar-Reihenfolge, null = kein frischer
 * Status), 'primary' => Name oder null, dazu 'multi' => true. Ohne Status des
 * primaeren Gateways der erste vorhandene, 'primary' null.
 */
/*
 * Latenz je Interface, Modus "gateway" (Issue #24): Bytes je Interface-Kuerzel
 * durch die Queues der Limiter $nums (aus "dnctl queue show"; $qname =
 * scg_dn_names()[1], Nummer => Name/Limiter).
 */
function scg_ar_queue_tag_bytes($lines, $qname, $nums) {
	$out = array();
	foreach (scg_dn_parse_queues($lines) as $qn => $q) {
		$info = $qname[$qn] ?? null;
		if (!$info || !in_array((int)($info['pipe'] ?? -1), $nums, true)) {
			continue;
		}
		if (preg_match('/^[DU]\d*_([A-Za-z0-9]+)_q/', (string)$info['name'], $m)) {
			$out[$m[1]] = ($out[$m[1]] ?? 0) + $q['bytes'];
		}
	}
	return $out;
}

/*
 * Aktive Interfaces eines Gateways nachfuehren: $act = Kuerzel => zuletzt aktiv,
 * $last = array(Zeit, Bytes je Kuerzel). Aktiv = mehr als SCG_AR_LAT_ACT_BPS
 * im Mittel seit der letzten Abfrage. Liefert true, wenn sich die Menge der
 * aktiven Interfaces (letzte SCG_AR_LAT_ACT_S Sekunden) geaendert hat.
 */
function scg_ar_lat_activity(&$act, &$last, $bytes, $now) {
	/* $act enthaelt nach jedem Aufruf nur noch aktive Interfaces: das ist der Stand vorher */
	$before = array_keys($act);
	if ($last !== null && $now > $last[0]) {
		$dt = $now - $last[0];
		foreach ($bytes as $tag => $b) {
			$prev = $last[1][$tag] ?? null;
			if ($prev !== null && $b >= $prev && ($b - $prev) / $dt >= SCG_AR_LAT_ACT_BPS) {
				$act[$tag] = $now;
			}
		}
	}
	$last = array($now, $bytes);
	foreach ($act as $tag => $t) {
		if ($t < $now - SCG_AR_LAT_ACT_S) {
			unset($act[$tag]);
		}
	}
	$after = array_keys($act);
	sort($before);
	sort($after);
	return $before !== $after;
}

/*
 * Messkanaele eines Gateway-Prozesses: nur Kanaele mit Probe-Regel auf diesem
 * Gateway; ohne Standardroute nur Interfaces, die das Gateway gerade nutzen.
 */
function scg_ar_lat_channels_for($all, $gw, $primary, $act) {
	$out = array();
	foreach ($all as $c) {
		if ($gw !== null && $c['gws'] && !in_array($gw, $c['gws'], true)) {
			continue;
		}
		if ($gw !== null && !$primary && !isset($act[$c['tag']])) {
			continue;
		}
		if ($gw !== null) {
			$c['gw'] = $gw;
		}
		$out[] = $c;
	}
	return $out;
}

function scg_ar_multi_status($stats, $primary, $pid = null) {
	$ok = array();
	foreach ((array)$stats as $gw => $st) {
		if (is_array($st)) {
			$ok[(string)$gw] = $st;
		}
	}
	if ($primary !== null && isset($ok[$primary])) {
		$main = $ok[$primary];
	} else {
		$primary = null;
		$main = $ok ? reset($ok) : array('t' => microtime(true), 'dirs' => array(), 'refl' => array(), 'bloat' => false,
			'mode' => '', 'err' => '', 'control' => false, 'paused' => false, 'hist' => array(), 'rhist' => array(),
			'iflat' => array(), 'iflat_class' => '');
	}
	$main['multi'] = true;
	$main['primary'] = $primary;
	$main['gws'] = $ok;
	$main['gwmode'] = true;
	if ($pid !== null) {
		$main['pid'] = $pid;
	}
	return $main;
}

/* Prozess noch da? */
function scg_ar_pid_alive($pid) {
	$pid = (int)$pid;
	if ($pid <= 1) {
		return false;
	}
	if (function_exists('posix_kill')) {
		return @posix_kill($pid, 0);
	}
	exec('/bin/kill -0 ' . $pid . ' 2>/dev/null', $o, $rc);
	return $rc == 0;
}

/* Statusdateien der Gateway-Prozesse (alle Gateways) */
function scg_ar_gw_status_files() {
	return glob(preg_replace('/(\.[a-z]+)$/', '_*$1', SCG_AR_STATUS)) ?: array();
}

/* ------------------------------------------------------------------ */
/* Pinger: Raw-ICMP-Socket, Fallback auf /sbin/ping                    */
/* ------------------------------------------------------------------ */

/*
 * Kanaele: 0 = Autorate-Pings (ohne Markierung, an keiner Queue vorbei),
 * 1..n = Latenz je Interface mit eigenem TOS-Wert. Jeder Kanal hat eine
 * eigene ICMP-ID: pf ordnet ICMP-States nach ID zu, mit gleicher ID wuerden
 * die markierten Pings im State der unmarkierten landen (ohne Queue).
 */
/* Interface der IPv4-Standardroute (bei einer Gateway-Gruppe das aktive Mitglied) */
function scg_ar_default_iface() {
	$o = array();
	exec('/sbin/route -n get default 2>/dev/null', $o);
	foreach ($o as $l) {
		if (preg_match('/^\s*interface:\s*(\S+)/', $l, $m)) {
			return $m[1];
		}
	}
	return null;
}

/* Jetzt in ms seit Mitternacht UTC (mit Nachkommastellen) */
function scg_ts_now() {
	return fmod(microtime(true) * 1000, SCG_AR_TS_DAY);
}

/* Differenz a - b zweier Tageszeiten in ms, Ueberlauf um Mitternacht beruecksichtigt */
function scg_ts_diff($a, $b) {
	$d = fmod($a - $b, SCG_AR_TS_DAY);
	if ($d > SCG_AR_TS_DAY / 2) {
		$d -= SCG_AR_TS_DAY;
	} elseif ($d <= -SCG_AR_TS_DAY / 2) {
		$d += SCG_AR_TS_DAY;
	}
	return $d;
}

/* Einweg-Zeiten aus array(t1, t2, t3, t4): array(hin, zurueck) inkl. unbekanntem Uhrenversatz */
function scg_ts_owd($ts) {
	return array(scg_ts_diff($ts[1], $ts[0]), scg_ts_diff($ts[3], $ts[2]));
}

/*
 * Basis der ICMP-IDs eines Prozesses: auf 64 ausgerichtet (Rest 1..31 =
 * Interface-Proben, 32..63 = Autorate-Ziele). Mehrere Dienst-Prozesse
 * (Modus "gateway") bekommen so nie dieselbe ID, solange sich ihre PIDs
 * nicht um ein Vielfaches von 1024 unterscheiden.
 */
function scg_ar_icmp_base($pid) {
	return ((int)$pid * 64) & 0xffff;
}

/* Zieladresse eines empfangenen IPv4-Pakets (Kopf inkl.) oder null */
function scg_ar_ip_dst($buf) {
	if (strlen($buf) < 20 || (ord($buf[0]) >> 4) != 4) {
		return null;
	}
	return inet_ntop(substr($buf, 16, 4));
}

/*
 * Gilt eine empfangene Antwort diesem Socket? Ungebunden alle; gebunden nur
 * Antworten an die eigene Adresse (der Raw-Socket sieht sonst auch die
 * Antworten der Prozesse anderer Gateways).
 */
function scg_ar_reply_for($buf, $bind) {
	return $bind === null || scg_ar_ip_dst($buf) === $bind;
}

class SCGPingerSocket {
	public $ok = false;
	public $err = '';
	public $mode = 'socket';
	private $sock;
	private $id;
	private $bind = null;         /* Absenderadresse (Modus "gateway": Adresse des Gateway-Interfaces) oder null */
	private $seq = 0;
	private $pending = array();
	private $gen = array();       /* Kanal => Generation (neue ICMP-ID) */
	private $slot = array();      /* Autorate-Ziel => Platz fuer die eigene ICMP-ID */
	private $gen0 = 0;            /* Generation der Autorate-IDs */
	private $tos = 0;             /* aktuell am Socket gesetzter TOS-Wert */
	private $expired = array();   /* als verloren gewertete Pings der letzten 10 s: Schluessel => Kanal */
	public $late = array(0, 0);   /* Antworten nach Ablauf (als verloren gezaehlt): Kanal 0 / Kanaele 1..n */
	/* Zaehler je Ziel: ip => array(Art => array(gesendet, beantwortet, verspaetet)); Art 0 = Autorate, 1 = Interface-Proben */
	public $count = array();
	public $sendErr = array();    /* Fehlercode (errno) => Anzahl fehlgeschlagener Sendungen */

	/*
	 * $bind = IPv4-Adresse, von der gesendet wird (Modus "gateway": Adresse
	 * des Gateway-Interfaces; pfSense schickt Verkehr von einer WAN-Adresse
	 * ueber dieses WAN hinaus). null = ungebunden (Standardroute).
	 */
	function __construct($bind = null) {
		if (!function_exists('socket_create')) {
			$this->err = 'PHP extension sockets missing';
			return;
		}
		$this->sock = $this->open($bind);
		if ($this->sock === false) {
			return;
		}
		/* ICMP-IDs je Prozess auf 64 ausgerichtet: mehrere Dienst-Prozesse teilen nie eine ID */
		$this->id = scg_ar_icmp_base(getmypid());
		$this->ok = true;
	}

	/* Raw-Socket oeffnen und ggf. an $bind binden; false bei Fehler ($this->err) */
	private function open($bind) {
		$sock = @socket_create(AF_INET, SOCK_RAW, 1);
		if ($sock === false) {
			$this->err = 'socket_create: ' . socket_strerror(socket_last_error());
			return false;
		}
		socket_set_nonblock($sock);
		/*
		 * Grosser Empfangspuffer: Der Raw-Socket bekommt jede ICMP-Antwort des
		 * Systems. Haengt der Dienst kurz (dnctl, Konfiguration lesen), liefe
		 * ein kleiner Puffer ueber und Antworten gingen als "Verlust" verloren.
		 */
		@socket_set_option($sock, SOL_SOCKET, SO_RCVBUF, 1048576);
		if ($bind !== null && !@socket_bind($sock, $bind, 0)) {
			$this->err = 'socket_bind ' . $bind . ': ' . socket_strerror(socket_last_error($sock));
			socket_close($sock);
			return false;
		}
		$this->bind = $bind;
		$this->tos = 0;
		return $sock;
	}

	/* Gebundene Absenderadresse oder null */
	function bound() {
		return $this->bind;
	}

	/*
	 * Absenderadresse wechseln (neuer Socket). Offene Pings werden verworfen,
	 * nicht als Verlust gezaehlt. Liefert true bei Erfolg; bei einem Fehler
	 * bleibt der alte Socket.
	 */
	function bindAddr($bind) {
		if (!$this->ok) {
			return false;
		}
		if ($bind === $this->bind) {
			return true;
		}
		$old = $this->bind;
		$sock = $this->open($bind);
		if ($sock === false) {
			$this->bind = $old;
			return false;
		}
		@socket_close($this->sock);
		$this->sock = $sock;
		$this->pending = array();
		$this->expired = array();
		$this->err = '';
		return true;
	}

	/* ICMP-ID je Kanal (1..n, Interface-Proben) und Generation: Rest mod 64 = 1..31 */
	function icmpId($ch) {
		return ($this->id + $ch + 64 * ($this->gen[$ch] ?? 0)) & 0xffff;
	}

	/*
	 * Autorate-Pings (Kanal 0): eigene ICMP-ID je Ziel, neue Generation alle
	 * paar Minuten (rotate0). Frueher liefen alle Ziele stundenlang unter
	 * einer ID; Einzeltests mit frischer ID verloren kaum etwas, der Dienst
	 * bei manchen Zielen ein Viertel. Rest mod 64 = 32..63, also nie gleich
	 * einer Proben-ID.
	 */
	function icmpId0($ip) {
		if (!isset($this->slot[$ip])) {
			$this->slot[$ip] = count($this->slot) % 32;
		}
		return ($this->id + 32 + $this->slot[$ip] + 64 * $this->gen0) & 0xffff;
	}

	function rotate0() {
		$this->gen0++;
	}

	/*
	 * Antwort von einem unserer Autorate-Ziele mit einer ID, die wir ihm
	 * gegeben haben (aktuelle oder vorige Generation)? Der Raw-Socket sieht
	 * auch Antworten auf Pings anderer Programme (Gateway-Ueberwachung,
	 * Reflektor-Auswahl); die zaehlen nicht.
	 */
	private function isOwnId0($id, $ip) {
		if (!isset($this->slot[$ip])) {
			return false;
		}
		foreach (array($this->gen0, $this->gen0 - 1) as $g) {
			if ($g >= 0 && $id == (($this->id + 32 + $this->slot[$ip] + 64 * $g) & 0xffff)) {
				return true;
			}
		}
		return false;
	}

	/*
	 * Neue Kanalliste (Kanal => TOS). Alle Kanaele bekommen eine neue ICMP-ID,
	 * damit pf neue States anlegt, die die aktuellen Regeln durchlaufen.
	 */
	function channels($tos, $ips, $interval_ms) {
		foreach ($this->pending as $k => $p) {
			if ($p[1] > 0) {
				unset($this->pending[$k]);
			}
		}
		foreach (array_keys($tos) as $ch) {
			$this->gen[$ch] = ($this->gen[$ch] ?? 0) + 1;
		}
	}

	private function setTos($tos) {
		if ($this->tos === $tos) {
			return;
		}
		$lvl = defined('IPPROTO_IP') ? IPPROTO_IP : 0;
		$opt = defined('IP_TOS') ? IP_TOS : (PHP_OS_FAMILY === 'Linux' ? 1 : 3);
		if (@socket_set_option($this->sock, $lvl, $opt, $tos)) {
			$this->tos = $tos;
		}
	}

	static function cksum($d) {
		if (strlen($d) % 2) {
			$d .= "\0";
		}
		$s = array_sum(unpack('n*', $d));
		while ($s >> 16) {
			$s = ($s & 0xffff) + ($s >> 16);
		}
		return ~$s & 0xffff;
	}

	function send($ip, $ch = 0, $tos = 0) {
		$this->setTos($tos);
		if ($this->tos !== $tos && $ch > 0) {
			/* TOS laesst sich nicht setzen: unmarkiert senden wuerde an der Queue vorbei messen */
			return;
		}
		$id = $ch > 0 ? $this->icmpId($ch) : $this->icmpId0($ip);
		$this->seq = ($this->seq + 1) & 0xffff;
		$payload = pack('J', hrtime(true)) . str_repeat("\0", 8);
		$hdr = pack('CCnnn', 8, 0, 0, $id, $this->seq);
		$pkt = pack('CCnnn', 8, 0, self::cksum($hdr . $payload), $id, $this->seq) . $payload;
		$k = $id . '|' . $ip . '|' . $this->seq;
		$this->pending[$k] = array(hrtime(true), $ch, $ip);
		$this->tally($ip, $ch, 0);
		$this->sendRaw($pkt, $ip, $k, $ch);
	}

	/*
	 * Senden; ein Fehler (z. B. ENOBUFS, EPERM durch pf) wird gezaehlt statt
	 * spaeter als Verlust: Fehlercode => Anzahl in $sendErr, je Ziel Zaehler 3.
	 */
	private function sendRaw($pkt, $ip, $k, $ch) {
		if (@socket_sendto($this->sock, $pkt, strlen($pkt), 0, $ip, 0) === false) {
			$e = socket_last_error($this->sock);
			socket_clear_error($this->sock);
			$this->sendErr[$e] = ($this->sendErr[$e] ?? 0) + 1;
			$this->tally($ip, $ch, 3);
			unset($this->pending[$k]);
		}
	}

	/*
	 * ICMP-Timestamp-Anfrage (Typ 13, nur Kanal 0). Die Antwort (Typ 14) traegt
	 * die Empfangs- und Sendezeit des Reflektors: daraus Verzoegerung je Richtung.
	 */
	function sendTs($ip) {
		$this->setTos(0);
		$id = $this->icmpId0($ip);
		$this->seq = ($this->seq + 1) & 0xffff;
		$t1 = scg_ts_now();
		$body = pack('NNN', ((int)floor($t1)) % SCG_AR_TS_DAY, 0, 0);
		$hdr = pack('CCnnn', 13, 0, 0, $id, $this->seq);
		$pkt = pack('CCnnn', 13, 0, self::cksum($hdr . $body), $id, $this->seq) . $body;
		$k = $id . '|' . $ip . '|' . $this->seq;
		$this->pending[$k] = array(hrtime(true), 0, $ip, $t1);
		$this->tally($ip, 0, 0);
		$this->sendRaw($pkt, $ip, $k, 0);
	}

	/*
	 * Wartet hoechstens $us Mikrosekunden; liefert array(array(ip, rtt_ms, Sendezeit ns, Kanal, ts), ...).
	 * ts = array(t1, t2, t3, t4) in ms seit Mitternacht UTC bei Timestamp-Antworten, sonst null;
	 * null auch, wenn der Reflektor keine Standardzeit liefert (hoechstes Bit gesetzt).
	 */
	function receive($us) {
		$out = array();
		$r = array($this->sock);
		$w = $e = null;
		$n = @socket_select($r, $w, $e, intdiv($us, 1000000), $us % 1000000);
		if (!$n) {
			return $out;
		}
		while (true) {
			$buf = '';
			$from = '';
			$port = 0;
			$len = @socket_recvfrom($this->sock, $buf, 2048, 0, $from, $port);
			if ($len === false || $len <= 0) {
				break;
			}
			$now = hrtime(true);
			$ihl = (ord($buf[0]) & 0x0f) * 4;
			if (strlen($buf) < $ihl + 8) {
				continue;
			}
			if (!scg_ar_reply_for($buf, $this->bind)) {
				/* Antwort an eine andere Adresse (anderes Gateway, anderer Prozess) */
				continue;
			}
			$h = unpack('Ctype/Ccode/ncks/nid/nseq', substr($buf, $ihl, 8));
			if ($h['type'] != 0 && $h['type'] != 14) {
				continue;
			}
			$k = $h['id'] . '|' . $from . '|' . $h['seq'];
			if (!isset($this->pending[$k]) && isset($this->expired[$k])) {
				/* Antwort kam, aber erst nach Ablauf: war als Verlust gezaehlt */
				$this->late[$this->expired[$k][1] > 0 ? 1 : 0]++;
				$this->tally($from, $this->expired[$k][1], 2);
				unset($this->expired[$k]);
				continue;
			}
			if (isset($this->pending[$k])) {
				/* ip, rtt_ms, Sendezeitpunkt (ns), Kanal, Timestamps */
				$p = $this->pending[$k];
				$this->tally($from, $p[1], 1);
				$ts = null;
				if ($h['type'] == 14 && isset($p[3]) && strlen($buf) >= $ihl + 20) {
					$t = unpack('Norig/Nrecv/Nxmit', substr($buf, $ihl + 8, 12));
					if ($t['recv'] < SCG_AR_TS_DAY && $t['xmit'] < SCG_AR_TS_DAY) {
						$ts = array($p[3], (float)$t['recv'], (float)$t['xmit'], $p[3] + ($now - $p[0]) / 1e6);
					}
				}
				$out[] = array($from, ($now - $p[0]) / 1e6, $p[0], $p[1], $ts);
				unset($this->pending[$k]);
			} elseif ($this->isOwnId0($h['id'], $from)) {
				/* Antwort mit unserer ID, aber ohne passende Anfrage (Diagnose) */
				$this->tally($from, 0, 4);
			}
		}
		return $out;
	}

	private function tally($ip, $ch, $what) {
		$kind = $ch > 0 ? 1 : 0;
		if (!isset($this->count[$ip][$kind])) {
			/* gesendet, beantwortet, verspaetet, Sendefehler, fremde Antwort */
			$this->count[$ip][$kind] = array(0, 0, 0, 0, 0);
		}
		$this->count[$ip][$kind][$what]++;
	}

	/* Unbeantwortete Pings nach $ms als verloren werten: array(array(ip, Kanal), ...) */
	function expire($ms) {
		$lost = array();
		$now = hrtime(true);
		$lim = $now - $ms * 1e6;
		foreach ($this->pending as $k => $p) {
			if ($p[0] < $lim) {
				$lost[] = array($p[2], $p[1]);
				$this->expired[$k] = array($now, $p[1]);
				unset($this->pending[$k]);
			}
		}
		foreach ($this->expired as $k => $e) {
			if ($e[0] < $now - 10e9) {
				unset($this->expired[$k]);
			}
		}
		return $lost;
	}
}

class SCGPingerProc {
	public $ok = false;
	public $err = '';
	public $mode = 'ping';
	private $procs = array();     /* "Kanal|ip" => array(Prozess, Pipe, Puffer, Kanal) */
	private $bind = null;         /* Absenderadresse (ping -S) oder null */
	private $ips = array();
	private $iv = 200;

	function __construct($ips, $interval_ms, $bind = null) {
		$this->bind = $bind;
		$this->ips = $ips;
		$this->iv = $interval_ms;
		foreach ($ips as $ip) {
			$this->spawn(0, $ip, 0, $interval_ms);
		}
		$this->ok = count($this->procs) > 0;
		if (!$this->ok) {
			$this->err = 'ping could not be started';
		}
	}

	private function spawn($ch, $ip, $tos, $interval_ms) {
		$base = array('/sbin/ping', '-n', '-i', sprintf('%.2f', max(0.05, $interval_ms / 1000)));
		if ($this->bind !== null) {
			$base[] = '-S';
			$base[] = $this->bind;
		}
		if ($tos) {
			$base[] = '-z';
			$base[] = (string)$tos;
		}
		if (file_exists('/usr/bin/stdbuf')) {
			$base = array_merge(array('/usr/bin/stdbuf', '-oL'), $base);
		}
		$p = @proc_open(array_merge($base, array($ip)), array(1 => array('pipe', 'w'), 2 => array('file', '/dev/null', 'w')), $pipes);
		if (is_resource($p)) {
			stream_set_blocking($pipes[1], false);
			$this->procs[$ch . '|' . $ip] = array($p, $pipes[1], '', $ch);
		}
	}

	/* Kanaele 1..n neu starten (neuer Prozess = neue ICMP-ID); je Ziel ein ping, zusammen 1 Ping je $interval_ms */
	function channels($tos, $ips, $interval_ms) {
		foreach ($this->procs as $k => $p) {
			if ($p[3] > 0) {
				@proc_terminate($p[0]);
				unset($this->procs[$k]);
			}
		}
		foreach ($tos as $ch => $t) {
			foreach ($ips as $ip) {
				$this->spawn($ch, $ip, $t, $interval_ms * max(1, count($ips)));
			}
		}
	}

	function send($ip, $ch = 0, $tos = 0) {
		/* ping sendet selbststaendig */
	}

	function bound() {
		return $this->bind;
	}

	/* Absenderadresse wechseln: Autorate-Pings neu starten (Kanaele 1..n startet channels() neu) */
	function bindAddr($bind) {
		if ($bind === $this->bind) {
			return true;
		}
		$this->bind = $bind;
		foreach ($this->procs as $k => $p) {
			if ($p[3] == 0) {
				@proc_terminate($p[0]);
				unset($this->procs[$k]);
			}
		}
		foreach ($this->ips as $ip) {
			$this->spawn(0, $ip, 0, $this->iv);
		}
		return true;
	}

	function sendTs($ip) {
		/* ohne Raw-Socket keine Timestamps; der Dienst nutzt dann Echo */
	}

	function receive($us) {
		$out = array();
		$r = array();
		foreach ($this->procs as $ip => $p) {
			$r[] = $p[1];
		}
		$w = $e = null;
		if (!$r || !@stream_select($r, $w, $e, intdiv($us, 1000000), $us % 1000000)) {
			return $out;
		}
		foreach ($this->procs as $ip => &$p) {
			$chunk = @fread($p[1], 65536);
			if ($chunk === false || $chunk === '') {
				continue;
			}
			$p[2] .= $chunk;
			while (($pos = strpos($p[2], "\n")) !== false) {
				$line = substr($p[2], 0, $pos);
				$p[2] = substr($p[2], $pos + 1);
				if (preg_match('/from ([\d.]+):.*time=([\d.]+) ms/', $line, $m)) {
					/* ping misst selbst; Verzoegerungen beim Auslesen verfaelschen nichts */
					$out[] = array($m[1], floatval($m[2]), null, $p[3]);
				}
			}
		}
		unset($p);
		return $out;
	}

	function expire($ms) {
		return array();
	}

	function close() {
		foreach ($this->procs as $p) {
			@proc_terminate($p[0]);
		}
	}
}

/* ------------------------------------------------------------------ */
/* Regelung                                                            */
/* ------------------------------------------------------------------ */

class SCGAutorate {
	public $cfg;
	public $dirs = array();
	public $refl = array();
	public $window = array();
	public $winsize = 6;      /* letzte n RTT-Proben ... */
	public $winbloat = 3;     /* ... davon mindestens m ueber Schwelle = Stau */
	public $bloat = false;
	public $bloatSince = null;    /* seit wann der Stau ununterbrochen anhaelt */
	public $idle = false;         /* keine Richtung nennenswert genutzt (< 2 % bzw. < 0,5 Mbit/s) */
	public $idleBloatSince = null;/* seit wann Stau ohne eigene Last anhaelt */
	public $decRefractory = 1.0;  /* s zwischen zwei Absenkungen */
	public $incHold = 3.0;        /* s keine Anhebung nach einer Absenkung */
	public $lowLoadDelay = 2.0;   /* s anhaltender Stau, bevor bei geringer Last gesenkt wird */
	public $lowLoadShare = 0.02;  /* Mindestlast (Anteil am Limit), damit eine Richtung als genutzt gilt */
	public $lowLoadKbit = 500;    /* und mindestens 0,5 Mbit/s Durchsatz */
	public $resets = 0;
	public $late = array(0, 0);   /* verspaetete Antworten (vom Pinger): Kanal 0 / Interface-Kanaele */
	/*
	 * Failover: null = Haupt-WAN aktiv; sonst array('if' => echtes Interface,
	 * 'descr', 'since', 'profile' => 'backup' (Ersatzwerte) | 'paused').
	 */
	public $failover = null;
	private $mainVals = array();    /* Hauptwerte je Richtung waehrend des Failovers */
	private $bkLearned = array();   /* gelernte Basis der Ersatzleitung je Richtung (kbit/s) */
	public $lastReset = null;     /* letzte Abweichung Kernel <-> gesetzter Wert (Diagnose) */
	/*
	 * ICMP-Timestamp: Reflektoren mit Rolle 'ctl' regeln, Echo-Ziele haben dann
	 * die Rolle 'ref' (Ausweichziel und Referenz fuer die Latenz je Interface).
	 * bloatDir = array('up' => bool, 'down' => bool), wenn der Stau einer
	 * Richtung zugeordnet werden konnte, sonst null (dann gelten die Lastregeln).
	 */
	public $tsmode = false;
	public $echoIps = array();
	public $bloatDir = null;
	public $refSamples = array();   /* Echo-Referenz im Timestamp-Betrieb: array(t, rtt) */
	public $owdRecent = array();    /* Anstieg je Richtung der letzten 2 s: array(t, ip, hin, zurueck) */
	public $owdMed = null;          /* Median ueber die Reflektoren im letzten Takt: array(hin, zurueck) */
	public $lastDir = null;         /* letzte aus Timestamps bestimmte Richtung: array(t, array('up','down')) */
	public $dirHeld = false;        /* bloatDir stammt aus lastDir (Antworten fehlten) */
	public $lastCtl = null;         /* Zeit der letzten Antwort eines Regel-Ziels */
	public $firstTick = null;
	public $blind = false;          /* seit SCG_AR_BLIND s keine Antwort: ohne Messung nicht anheben, nicht lernen */
	public $cuts = array();         /* letzte Absenkungen (Diagnose) */
	public $pcount = array();       /* Zaehler je Ziel vom Pinger */
	public $sendErr = array();      /* Sendefehler vom Pinger: errno => Anzahl */
	public $tsInfo = array();       /* Herkunft der Reflektoren fuer die Anzeige */
	private $savedBase = array();
	private $savedUp = array();
	/*
	 * Grundlatenzen je Leitung: jede Leitung (Gateway im Modus "gateway",
	 * Haupt-WAN bzw. Failover-Interface im Einzel-Modus) hat ihre eigene
	 * Grundlatenz je Ziel. Sonst gilt auf einer langsameren Leitung jede
	 * Probe als Stau. lineKey = aktuelle Leitung, lineBase = Schluessel =>
	 * array('refl' => ip => ms, 'tsup' => ip => ms).
	 */
	private $lineKey = null;
	private $lineBase = array();
	private $lineLegacy = false;    /* Gedaechtnisdatei ohne Grundlatenzen je Leitung */
	public $discarded = 0;        /* wegen Verarbeitungspause verworfene Proben */
	public $stalls = array('n' => 0, 'max' => 0.0, 'why' => array(), 'maxby' => array());  /* Pausen > 20 ms: Anzahl, laengste (ms), groesster Anteil je Abschnitt (Issue #16) */
	public $source = array('kind' => 'limiter');   /* woher "erreicht" kommt */

	public $learnHold = 10.0;     /* s ohne Stau unter Last, bevor die gelernte Basis steigt */
	public $recoverAfter = 300.0; /* s ruhig (wenig Last, kein Stau, kein Schnitt), bevor die gelernte Basis zur Basis zurueckkehrt (Issue #25) */
	public $recoverTau = 600.0;   /* Zeitkonstante der Rueckkehr: nach 30 min ~95 % des Weges */
	public $control = true;       /* false = nur messen, Limiter nie veraendern */
	public $paused = false;       /* Speedtest laeuft: nicht regeln, nichts lernen */
	/* Latenzverlauf: je Sekunde min/avg/max/Anzahl/Verluste ueber alle Ziele */
	public $hist = array();
	public $histLen = 300;        /* Sekunden Latenzverlauf (kombinierter Graph: 5 min) */
	/* Limit/erreicht je Richtung und Sekunde, damit Limiter Live den Verlauf beim Oeffnen sofort zeigt */
	public $rhist = array();
	public $rhistLen = 300;
	public $cur = null;           /* laufende Sekunde */
	public $samples = array();    /* letzte Rohproben array(t, rtt, delta) fuer Kennzahlen */
	/* Latenz je Interface (durch die gewaehlte Queue des Interfaces): Tag => Kanal */
	public $lat = array();
	public $latLen = 120;         /* Sekunden Verlauf je Interface */
	/*
	 * Modus "gateway": geregelt wird nur das Limiter-Paar des aktiven Gateways
	 * mit dessen Profil. gw = array('name', 'pair', 'real', 'descr', 'cap', 'since', 'enable') oder null.
	 */
	public $gwmode = false;
	public $gw = null;
	public $gwLearned = array();   /* gelernte Basis je Gateway: Gateway => Richtung => kbit/s */
	public $gwcap = false;         /* aktives Gateway mit begrenztem Datenvolumen */
	public $sleeping = false;      /* Datenvolumen: Pings schlafen, Leitung im Leerlauf */
	public $capIdleSince = null;
	public $capSleepSecs = 30;
	public $ifRate = array();      /* Durchsatz am Mess-Interface je Richtung (kbit/s) */
	private $ifLast = null;
	private $pname = null;         /* letzte Zuordnung Limiter-Nummer => Name (resolve) */
	private $singleLearned = array();   /* gelernte Basis des Einzel-Modus bleibt im Modus "gateway" erhalten */
	/*
	 * Ein Prozess je Gateway (Issue #22): Zustand des Gateways (scg_ar_gw_state),
	 * Gateways des Limiter-Paars, pfSense-Status, Absenderadresse der Pings,
	 * Standardroute ueber dieses Gateway. holdBase = Limits auf der Basis halten
	 * (Gateway down und ohne Verkehr).
	 */
	public $gwstate = null;
	public $gwList = array();
	public $gwonline = null;
	public $bindAddr = null;
	public $primary = null;
	public $holdBase = false;

	/*
	 * $saved = Inhalt der Gedaechtnisdatei: array('refl' => ip => Grundlatenz,
	 * 'learned' => richtung => array('pipe' => Name, 'kbit' => Rate)).
	 * Aeltere Dateien enthalten nur ip => Grundlatenz.
	 */
	function __construct($cfg, $saved = array(), $gwmode = false) {
		$this->cfg = $cfg;
		$this->control = !empty($cfg['enable']);
		$this->gwmode = (bool)$gwmode;
		$baselines = isset($saved['refl']) && is_array($saved['refl']) ? $saved['refl'] : (isset($saved['learned']) ? array() : $saved);
		$learned = isset($saved['learned']) && is_array($saved['learned']) ? $saved['learned'] : array();
		$this->bkLearned = isset($saved['learned_bk']) && is_array($saved['learned_bk']) ? $saved['learned_bk'] : array();
		$this->gwLearned = isset($saved['learned_gw']) && is_array($saved['learned_gw']) ? $saved['learned_gw'] : array();
		$this->lineBase = isset($saved['refl_line']) && is_array($saved['refl_line']) ? $saved['refl_line'] : array();
		$this->lineLegacy = !isset($saved['refl_line']);
		if ($this->lineLegacy) {
			/*
			 * Aeltere Datei: die gelernte Basis je Gateway entstand mit der
			 * Grundlatenz einer anderen Leitung (falsche Staus) - einmal verwerfen.
			 */
			$this->gwLearned = array();
		}
		$this->singleLearned = $learned;
		/* Modus "gateway": Richtungen setzt erst setGateway() */
		foreach ($this->gwmode ? array() : array('down', 'up') as $d) {
			$c = $cfg[$d];
			if (($c['pipe'] ?? '') === '') {
				continue;
			}
			$this->dirs[$d] = $this->newDir($c['pipe'], floatval($c['min']) * 1000, floatval($c['base']) * 1000, floatval($c['max']) * 1000);
			/* Gelernte Basis vom letzten Lauf uebernehmen, wenn es derselbe Limiter ist */
			$x = &$this->dirs[$d];
			if (!empty($cfg['learnbase']) && isset($learned[$d]['pipe'], $learned[$d]['kbit']) &&
			    $learned[$d]['pipe'] === $c['pipe'] && is_numeric($learned[$d]['kbit'])) {
				$x['learned'] = max($x['min'], min($x['max'], floatval($learned[$d]['kbit'])));
				$x['shaper'] = $x['learned'];
			}
			unset($x);
		}
		$this->tsmode = (($cfg['pingmode'] ?? 'echo') === 'ts');
		$this->savedBase = is_array($baselines) ? $baselines : array();
		$this->savedUp = isset($saved['tsup']) && is_array($saved['tsup']) ? $saved['tsup'] : array();
		$this->echoIps = scg_ar_iplist($cfg['reflectors']);
		foreach ($this->echoIps as $ip) {
			$this->refl[$ip] = $this->newRefl($ip, $this->tsmode ? 'ref' : 'ctl', false);
		}
		if (!$this->gwmode) {
			$this->switchLine('main');
		}
	}

	/* Grundlatenzen der laufenden Leitung (Ziele und gemerkte) */
	private function lineSnapshot() {
		$b = $this->savedBase;
		$u = $this->savedUp;
		foreach ($this->refl as $ip => $r) {
			if ($r['baseline'] !== null) {
				$b[$ip] = round($r['baseline'], 2);
			}
			if ($r['upbase'] !== null) {
				$u[$ip] = round($r['upbase'], 2);
			}
		}
		return array('refl' => $b, 'tsup' => $u);
	}

	/*
	 * Leitung wechseln: Grundlatenzen der bisherigen merken, die der neuen
	 * laden. Eine Leitung ohne gemerkte Werte lernt sie frisch (erste Probe,
	 * danach faellt die Grundlatenz schnell nach). Nur beim allerersten Aufruf
	 * mit einer alten Gedaechtnisdatei gelten deren Werte fuer die erste Leitung.
	 */
	function switchLine($key) {
		$key = (string)$key;
		if ($this->lineKey === $key) {
			return;
		}
		if ($this->lineKey !== null) {
			$this->lineBase[$this->lineKey] = $this->lineSnapshot();
		}
		if (isset($this->lineBase[$key]) && is_array($this->lineBase[$key])) {
			$this->savedBase = is_array($this->lineBase[$key]['refl'] ?? null) ? $this->lineBase[$key]['refl'] : array();
			$this->savedUp = is_array($this->lineBase[$key]['tsup'] ?? null) ? $this->lineBase[$key]['tsup'] : array();
		} elseif (!($this->lineKey === null && $this->lineLegacy)) {
			$this->savedBase = array();
			$this->savedUp = array();
		}
		$this->lineKey = $key;
		foreach ($this->refl as $ip => &$r) {
			$r['baseline'] = isset($this->savedBase[$ip]) && is_numeric($this->savedBase[$ip]) ? floatval($this->savedBase[$ip]) : null;
			$r['upbase'] = ($r['ts'] && isset($this->savedUp[$ip]) && is_numeric($this->savedUp[$ip])) ? floatval($this->savedUp[$ip]) : null;
			$r['rtt'] = null;
			$r['delta'] = null;
			$r['dup'] = null;
			$r['ddown'] = null;
		}
		unset($r);
		$this->refSamples = array();
	}

	/* Schluessel der aktuellen Leitung (Diagnose/Tests) */
	function lineKey() {
		return $this->lineKey;
	}

	/* Neue Richtung (Werte in kbit/s) */
	private function newDir($pipe, $min, $base, $max) {
		return array(
			'pipe' => $pipe, 'num' => null,
			'min' => $min, 'base' => $base, 'max' => $max,
			'shaper' => $base, 'applied' => null,
			'achieved' => 0.0, 'lastBytes' => null, 'lastT' => null, 'load' => 0.0,
			'lastDec' => -1e9, 'state' => 'start', 'cleanSince' => null,
			'quietSince' => null, 'busyAt' => null, 'recT' => null, 'recovering' => false,
			'learned' => $base, 'hold' => false,
			'limbw' => scg_ar_pipe_cfg_mbit($pipe) * 1000,
		);
	}

	private function newRefl($ip, $role, $ts) {
		/* Gemerkte Grundlatenz verhindert, dass ein Start waehrend Last den Stau als normal lernt */
		$b = isset($this->savedBase[$ip]) && is_numeric($this->savedBase[$ip]) ? floatval($this->savedBase[$ip]) : null;
		$u = ($ts && isset($this->savedUp[$ip]) && is_numeric($this->savedUp[$ip])) ? floatval($this->savedUp[$ip]) : null;
		return array('baseline' => $b, 'rtt' => null, 'delta' => null, 'last' => 0.0, 'lost' => 0,
			'role' => $role, 'ts' => $ts, 'upbase' => $u, 'dup' => null, 'ddown' => null, 'tslast' => 0.0);
	}

	/*
	 * Timestamp-Reflektoren setzen (Rolle 'ctl'). Bekannte behalten ihre
	 * Grundlatenzen; Echo-Ziele bleiben als Rolle 'ref'.
	 */
	function setTsReflectors($ips) {
		$new = array();
		foreach ($ips as $ip) {
			$old = $this->refl[$ip] ?? null;
			if ($old && $old['role'] === 'ctl' && $old['ts']) {
				$new[$ip] = $old;
			} else {
				$new[$ip] = $this->newRefl($ip, 'ctl', true);
			}
		}
		foreach ($this->echoIps as $ip) {
			if (!isset($new[$ip])) {
				$new[$ip] = $this->refl[$ip] ?? $this->newRefl($ip, 'ref', false);
				$new[$ip]['role'] = $this->tsmode ? 'ref' : 'ctl';
			}
		}
		foreach ($this->refl as $ip => $r) {
			if ($r['baseline'] !== null) {
				$this->savedBase[$ip] = $r['baseline'];
			}
			if ($r['upbase'] !== null) {
				$this->savedUp[$ip] = $r['upbase'];
			}
		}
		$this->refl = $new;
	}

	/*
	 * Median der Richtungs-Anstiege ueber die Reflektoren: je Reflektor das
	 * Mittel der letzten Sekunde. Braucht mindestens 2 Reflektoren (oder alle,
	 * wenn nur einer eingetragen ist). Liefert array(hin, zurueck) oder null.
	 */
	function owdMedian($now) {
		$per = array();
		foreach ($this->owdRecent as $o) {
			if ($o[0] >= $now - 1.0) {
				$per[$o[1]][] = array($o[2], $o[3]);
			}
		}
		$nts = 0;
		foreach ($this->refl as $r) {
			$nts += ($r['role'] === 'ctl' && $r['ts']) ? 1 : 0;
		}
		if (count($per) < min(2, max(1, $nts))) {
			return null;
		}
		$us = $ds = array();
		foreach ($per as $list) {
			$us[] = array_sum(array_column($list, 0)) / count($list);
			$ds[] = array_sum(array_column($list, 1)) / count($list);
		}
		$med = function ($v) {
			sort($v);
			$n = count($v);
			return ($n % 2) ? $v[intdiv($n, 2)] : ($v[$n / 2 - 1] + $v[$n / 2]) / 2;
		};
		return array($med($us), $med($ds));
	}

	/* Liefert mindestens ein Timestamp-Reflektor Antworten (letzte 5 s)? */
	/*
	 * Leitung gerade gestaut? Stau im Fenster oder eine Absenkung in den
	 * letzten $secs s. Dann keine Reflektor-Auswahl: unter Stau sehen alle
	 * Kandidaten langsam aus oder verlieren Antworten.
	 */
	function congested($now, $secs = 120) {
		if ($this->bloat) {
			return true;
		}
		foreach ($this->cuts as $c) {
			if (($c['t'] ?? 0) >= $now - $secs) {
				return true;
			}
		}
		return false;
	}

	function tsActive($now) {
		foreach ($this->refl as $r) {
			if ($r['role'] === 'ctl' && $r['ts'] && $r['last'] >= $now - 5) {
				return true;
			}
		}
		return false;
	}

	/* Reflektoren, die seit $secs keine Antwort mehr geschickt haben (nur Rolle ctl, Timestamp) */
	function deadTs($now, $secs = 30) {
		$out = array();
		foreach ($this->refl as $ip => $r) {
			if ($r['role'] === 'ctl' && $r['ts'] && $r['lost'] >= 10 && $r['last'] < $now - $secs) {
				$out[] = $ip;
			}
		}
		return $out;
	}

	/*
	 * Neue RTT-Probe; $ts = array(t1, t2, t3, t4) bei einer Timestamp-Antwort.
	 * Die Einweg-Zeiten enthalten einen unbekannten, festen Uhrenversatz. Er
	 * faellt heraus, weil nur der Anstieg ueber die Grundwerte zaehlt:
	 * Anstieg Upload = hin - Grundwert hin, Anstieg Download = RTT-Anstieg - Anstieg Upload.
	 */
	function onRtt($ip, $rtt, $now, $ts = null) {
		if (!isset($this->refl[$ip])) {
			return;
		}
		$thr = floatval($this->cfg['threshold']);
		$r = &$this->refl[$ip];
		if ($r['baseline'] === null) {
			$r['baseline'] = $rtt;
		}
		$delta = $rtt - $r['baseline'];
		/* Echo-Ziel im Timestamp-Betrieb: nur Referenz, solange Reflektoren antworten */
		$ctl = ($r['role'] === 'ctl') || !$this->tsActive($now);
		if ($r['role'] === 'ref') {
			$this->refSamples[] = array($now, $rtt);
			while ($this->refSamples && $this->refSamples[0][0] < $now - 10) {
				array_shift($this->refSamples);
			}
		}
		if ($this->paused) {
			/* Speedtest: Latenz nur aufzeichnen, Grundlatenz und Stau-Fenster bleiben unberuehrt */
			$r['rtt'] = $rtt;
			$r['delta'] = $delta;
			$r['last'] = $now;
			$r['lost'] = 0;
			if ($ctl) {
				$this->record($now, $rtt, $delta, false);
			}
			unset($r);
			return;
		}
		if ($delta < 0) {
			/* Grundlatenz faellt schnell nach */
			$r['baseline'] += 0.5 * $delta;
		} elseif ($delta < $thr) {
			/* ... steigt nur sehr langsam und nur ohne Stau */
			$r['baseline'] += 0.002 * $delta;
		} elseif ($this->idle && $this->idleBloatSince !== null && $now - $this->idleBloatSince >= 60) {
			/*
			 * Hohe Latenz seit ueber 60 s, obwohl wir kaum Verkehr haben: Das
			 * ist nicht unser Stau, oder die Grundlatenz hat sich dauerhaft
			 * veraendert (anderer Weg, anderer Anschluss). Sehr langsam
			 * nachziehen. Kurze Staus beim Provider bleiben so sichtbar.
			 */
			$r['baseline'] += 0.001 * $delta;
		}
		$r['rtt'] = $rtt;
		$r['delta'] = $rtt - $r['baseline'];
		$r['last'] = $now;
		$r['lost'] = 0;
		if (!$ctl) {
			unset($r);
			return;
		}
		$dr = $r['delta'];
		$du = $dd = null;
		if ($ts !== null && $r['ts']) {
			list($up) = scg_ts_owd($ts);
			/* Erster Wert oder Uhrsprung des Reflektors (bei freier Leitung): neu aufsetzen */
			if ($r['upbase'] === null || (abs($up - $r['upbase']) > 2000 && $dr < $thr / 2)) {
				$r['upbase'] = $up;
			}
			$x = $up - $r['upbase'];
			if ($dr < $thr / 2) {
				/* Freie Leitung: Aenderungen der Aufteilung sind Uhrendrift, nachziehen */
				$r['upbase'] += ($x < 0 ? 0.1 : 0.02) * $x;
			}
			$du = $up - $r['upbase'];
			$dd = $dr - $du;
			$r['dup'] = $du;
			$r['ddown'] = $dd;
			$r['tslast'] = $now;
			$this->owdRecent[] = array($now, $ip, $du, $dd);
			while ($this->owdRecent && $this->owdRecent[0][0] < $now - 2) {
				array_shift($this->owdRecent);
			}
		}
		$this->record($now, $rtt, $dr, false, $du, $dd);
		/* Fenster: array(Stau, Upload betroffen, Download betroffen, Richtung bekannt) */
		$bl = ($dr > $thr);
		$e = array($bl, false, false, false);
		if ($bl && $du !== null) {
			/* Richtung betroffen: eigener Anstieg mindestens halbe Schwelle und mindestens ein Viertel des Ganzen */
			$share = max(0.0, min($dr, $du)) / $dr;
			$e = array(true, $du >= $thr / 2 && $share >= 0.25, $dd >= $thr / 2 && $share <= 0.75, true);
		}
		$this->window[] = $e;
		$this->lastCtl = $now;
		if (count($this->window) > $this->winsize) {
			array_shift($this->window);
		}
		unset($r);
	}

	function onLost($ip, $now = null) {
		if (isset($this->refl[$ip])) {
			$now = $now ?? microtime(true);
			$this->refl[$ip]['lost']++;
			if ($this->refl[$ip]['role'] === 'ref') {
				$this->refSamples[] = array($now, null);
			}
			if ($this->refl[$ip]['role'] === 'ctl' || !$this->tsActive($now)) {
				$this->record($now, null, null, true);
			}
		}
	}

	/* Probe in den Sekundenverlauf eintragen */
	function record($now, $rtt, $delta, $lost, $dup = null, $ddown = null) {
		$sec = (int)floor($now);
		if ($this->cur === null || $this->cur['t'] != $sec) {
			$this->flushSecond();
			$this->cur = array('t' => $sec, 'min' => null, 'max' => null, 'sum' => 0.0, 'n' => 0, 'lost' => 0);
		}
		if ($lost) {
			$this->cur['lost']++;
			$this->samples[] = array($now, null, null);
		} else {
			$c = &$this->cur;
			$c['min'] = ($c['min'] === null) ? $rtt : min($c['min'], $rtt);
			$c['max'] = ($c['max'] === null) ? $rtt : max($c['max'], $rtt);
			$c['sum'] += $rtt;
			$c['n']++;
			unset($c);
			$this->samples[] = array($now, $rtt, $delta, $dup, $ddown);
		}
		/* Rohproben der letzten 10 s behalten */
		while ($this->samples && $this->samples[0][0] < $now - 10) {
			array_shift($this->samples);
		}
	}

	function flushSecond() {
		if ($this->cur === null) {
			return;
		}
		$c = $this->cur;
		$base = array();
		$tsa = $this->tsActive((float)$c['t'] + 1);
		foreach ($this->refl as $r) {
			/* Grundlatenz der Ziele, die gerade den Verlauf bilden */
			if ($r['baseline'] !== null && ($r['role'] === 'ctl') === ($tsa || !$this->tsmode)) {
				$base[] = $r['baseline'];
			}
		}
		$this->hist[] = array($c['t'], $c['min'] === null ? null : round($c['min'], 1),
			$c['n'] ? round($c['sum'] / $c['n'], 1) : null, $c['max'] === null ? null : round($c['max'], 1),
			$c['n'], $c['lost'], $base ? round(array_sum($base) / count($base), 1) : null);
		while (count($this->hist) > $this->histLen) {
			array_shift($this->hist);
		}
	}

	/* Limit und erreichten Durchsatz je Sekunde festhalten (letzter Wert der Sekunde zaehlt) */
	function recordRates($now) {
		$sec = (int)floor($now);
		foreach ($this->dirs as $d => $x) {
			$e = array($sec, (int)round($x['shaper']), (int)round($x['achieved']));
			$n = count($this->rhist[$d] ?? array());
			if ($n && $this->rhist[$d][$n - 1][0] == $sec) {
				$this->rhist[$d][$n - 1] = $e;
			} else {
				$this->rhist[$d][] = $e;
			}
			while (count($this->rhist[$d]) > $this->rhistLen) {
				array_shift($this->rhist[$d]);
			}
		}
	}

	/*
	 * Minutenwert fuer den Langzeitgraphen aus den Sekundenverlaeufen:
	 * l = [min, Mittel, max, P95, verloren, Proben, Grundlatenz] in ms,
	 * d/u = [Limit Mittel, erreicht Mittel, erreicht max] in kbit/s, mx = Autorate-Maximum.
	 */
	function minuteRecord($m0) {
		$m1 = $m0 + 60;
		$avgs = array();
		$mn = null;
		$mx = null;
		$lost = 0;
		$n = 0;
		$base = null;
		foreach ($this->hist as $r) {
			if ($r[0] < $m0 || $r[0] >= $m1) {
				continue;
			}
			$lost += $r[5];
			$n += $r[4];
			if ($r[2] !== null) {
				$avgs[] = $r[2];
				$mn = ($mn === null) ? $r[1] : min($mn, $r[1]);
				$mx = ($mx === null) ? $r[3] : max($mx, $r[3]);
			}
			if ($r[6] !== null) {
				$base = $r[6];
			}
		}
		$rec = array('t' => $m0);
		if ($avgs || $lost) {
			$p95 = null;
			if ($avgs) {
				$sv = $avgs;
				sort($sv);
				$p95 = $sv[(int)floor(0.95 * (count($sv) - 1))];
			}
			$rec['l'] = array($mn, $avgs ? round(array_sum($avgs) / count($avgs), 1) : null, $mx, $p95, $lost, $n, $base);
		}
		foreach ($this->dirs as $d => $x) {
			$lim = $ach = array();
			foreach ($this->rhist[$d] ?? array() as $r) {
				if ($r[0] >= $m0 && $r[0] < $m1) {
					$lim[] = $r[1];
					$ach[] = $r[2];
				}
			}
			if ($lim) {
				$rec[$d == 'down' ? 'd' : 'u'] = array((int)round(array_sum($lim) / count($lim)),
					(int)round(array_sum($ach) / count($ach)), max($ach));
				$rec['mx'][$d] = (int)$x['max'];
			}
		}
		if ($this->paused) {
			$rec['p'] = 1;
		}
		return (count($rec) > 1) ? $rec : null;
	}

	/*
	 * Kanaele der Latenzmessung je Interface setzen: array(array('tag', 'if', 'tos', 'class'), ...).
	 * Bleibt ein Interface mit demselben TOS-Wert und derselben Klasse, bleibt auch sein Verlauf.
	 */
	function setLatChannels($list) {
		$new = array();
		foreach ($list as $c) {
			$old = $this->lat[$c['tag']] ?? null;
			$cls = (string)($c['class'] ?? '');
			if ($old && $old['tos'] == $c['tos'] && $old['class'] === $cls) {
				$old['if'] = $c['if'];
				$new[$c['tag']] = $old;
			} else {
				$new[$c['tag']] = array('tag' => $c['tag'], 'if' => $c['if'], 'tos' => (int)$c['tos'], 'class' => $cls,
					'samples' => array(), 'hist' => array(), 'cur' => null);
			}
		}
		$this->lat = $new;
	}

	function onLatRtt($tag, $rtt, $now) {
		$this->latRecord($tag, $now, $rtt);
	}

	function onLatLost($tag, $now) {
		$this->latRecord($tag, $now, null);
	}

	/* Probe eines Interfaces: Rohproben 10 s, Sekundenmittel fuer den Verlauf */
	function latRecord($tag, $now, $rtt) {
		if (!isset($this->lat[$tag])) {
			return;
		}
		$c = &$this->lat[$tag];
		$sec = (int)floor($now);
		if ($c['cur'] === null || $c['cur'][0] != $sec) {
			$this->latFlush($c);
			$c['cur'] = array($sec, 0.0, 0, 0);
		}
		if ($rtt === null) {
			$c['cur'][3]++;
		} else {
			$c['cur'][1] += $rtt;
			$c['cur'][2]++;
		}
		$c['samples'][] = array($now, $rtt);
		while ($c['samples'] && $c['samples'][0][0] < $now - 10) {
			array_shift($c['samples']);
		}
		unset($c);
	}

	/* Sekundenwert [t, Mittel ms oder null, verloren] in den Verlauf */
	private function latFlush(&$c) {
		if ($c['cur'] === null) {
			return;
		}
		$k = $c['cur'];
		$c['hist'][] = array($k[0], $k[2] ? round($k[1] / $k[2], 1) : null, $k[3]);
		while (count($c['hist']) > $this->latLen) {
			array_shift($c['hist']);
		}
		$c['cur'] = null;
	}

	/* Status je Interface; vergangene Sekunden werden dabei abgeschlossen */
	function latStatus($now = null) {
		$now = $now ?? microtime(true);
		$out = array();
		foreach ($this->lat as $tag => &$c) {
			if ($c['cur'] !== null && $c['cur'][0] < (int)floor($now)) {
				$this->latFlush($c);
			}
			while ($c['samples'] && $c['samples'][0][0] < $now - 10) {
				array_shift($c['samples']);
			}
			/* WAN-Referenz ueber denselben Zeitraum wie die Proben des Interfaces
			 * (nach einer Pause, z. B. Speedtest, enthielte sie sonst noch alte Werte) */
			$from = $c['samples'] ? $c['samples'][0][0] : $now;
			$ref = array();
			/* Im Timestamp-Betrieb pingen die Interface-Proben die Echo-Ziele: Referenz von dort */
			foreach (($this->tsmode && $this->refSamples ? $this->refSamples : $this->samples) as $s) {
				if ($s[0] >= $from) {
					$ref[] = $s;
				}
			}
			$out[] = array('tag' => (string)$tag, 'if' => $c['if'], 'tos' => sprintf('0x%02x', $c['tos']), 'class' => $c['class'],
				'stats' => self::sampleStats($c['samples']), 'ref' => self::sampleStats($ref), 'hist' => $c['hist']);
		}
		unset($c);
		return $out;
	}

	/* Kennzahlen der letzten 10 s: Mittel, 95-%-Wert, Jitter, Verlust */
	function stats() {
		$st = self::sampleStats($this->samples);
		/* Mittlerer Anstieg je Richtung (nur Timestamp-Proben) */
		$u = $d = array();
		foreach ($this->samples as $s) {
			if (isset($s[3]) && $s[3] !== null) {
				$u[] = $s[3];
				$d[] = $s[4];
			}
		}
		$st['up'] = $u ? round(array_sum($u) / count($u), 1) : null;
		$st['down'] = $d ? round(array_sum($d) / count($d), 1) : null;
		return $st;
	}

	/* $samples = array(array(t, rtt oder null bei Verlust, ...), ...) */
	static function sampleStats($samples) {
		$r = array();
		$lost = 0;
		$jit = 0.0;
		foreach ($samples as $s) {
			if ($s[1] === null) {
				$lost++;
				continue;
			}
			$r[] = $s[1];
		}
		/* Jitter als mittlere Abweichung vom Mittelwert ueber alle Ziele */
		$n = count($r);
		if ($n == 0) {
			return array('n' => 0, 'avg' => null, 'p95' => null, 'min' => null, 'max' => null, 'jitter' => null,
				'loss' => ($lost ? 100.0 : 0.0));
		}
		$avg = array_sum($r) / $n;
		foreach ($r as $v) {
			$jit += abs($v - $avg);
		}
		sort($r);
		return array('n' => $n, 'avg' => round($avg, 1), 'p95' => round($r[(int)floor(0.95 * ($n - 1))], 1),
			'min' => round($r[0], 1), 'max' => round($r[$n - 1], 1), 'jitter' => round($jit / $n, 1),
			'loss' => round(100.0 * $lost / ($n + $lost), 1));
	}

	/* Inhalt der Gedaechtnisdatei: Grundlatenzen und gelernte Basis */
	function memory() {
		$b = array();
		foreach ($this->refl as $ip => $r) {
			if ($r['baseline'] !== null) {
				$b[$ip] = round($r['baseline'], 2);
			}
		}
		$u = array();
		foreach ($this->refl as $ip => $r) {
			if ($r['upbase'] !== null) {
				$u[$ip] = round($r['upbase'], 2);
			}
		}
		$l = array();
		foreach ($this->dirs as $d => $x) {
			$l[$d] = array('pipe' => $x['pipe'], 'kbit' => round($x['learned']));
		}
		$lb = $this->bkLearned;
		if ($this->failover && $this->failover['profile'] === 'backup') {
			foreach ($this->dirs as $d => $x) {
				$lb[$d] = round($x['learned']);
			}
		}
		/* Gelernte Basis des Haupt-WANs bleibt waehrend des Failovers die alte */
		foreach ($this->mainVals as $d => $mv) {
			$l[$d]['kbit'] = round($mv['learned']);
		}
		$lines = $this->lineBase;
		if ($this->lineKey !== null) {
			$lines[$this->lineKey] = $this->lineSnapshot();
		}
		if ($this->gwmode) {
			/* Einzel-Modus-Werte unveraendert behalten (Rueckkehr zu "single") */
			return array('refl' => $b, 'tsup' => $u, 'learned' => $this->singleLearned, 'learned_bk' => $this->bkLearned,
				'learned_gw' => $this->gwLearnedNow(), 'refl_line' => $lines);
		}
		return array('refl' => $b, 'tsup' => $u, 'learned' => $l, 'learned_bk' => $lb, 'learned_gw' => $this->gwLearned,
			'refl_line' => $lines);
	}

	/* Gelernte Basis je Gateway, das aktive mit den laufenden Werten */
	function gwLearnedNow() {
		$out = $this->gwLearned;
		if ($this->gw !== null) {
			foreach ($this->dirs as $d => $x) {
				if (empty($x['hold'])) {
					$out[$this->gw['name']][$d] = round($x['learned']);
				}
			}
		}
		return $out;
	}

	/*
	 * Modus "gateway": aktives Gateway setzen. $prof = Eintrag aus
	 * scg_ar_gw_profiles() oder null (Gateway ohne eigenes Limiter-Paar),
	 * $info = Eintrag aus scg_gateways() oder null. Geregelt werden die
	 * Limiter des Paars mit den Werten des Profils und der eigenen gelernten
	 * Basis des Gateways; ohne eingeschaltetes Profil bzw. ohne Werte einer
	 * Richtung wird diese nur gemessen (Zustand gw_off). Die Bewertung
	 * beginnt frisch (wie beim Failover). Liefert die Limiter-Namen, die bisher
	 * geregelt wurden und jetzt nicht mehr: deren konfigurierte Bandbreite
	 * muss der Aufrufer wiederherstellen (scg_ar_restore_pipes).
	 */
	function setGateway($name, $prof, $info, $now) {
		$old = array();
		foreach ($this->dirs as $d => $x) {
			if (empty($x['hold'])) {
				$old[] = $x['pipe'];
			}
		}
		$this->gwLearned = $this->gwLearnedNow();
		$this->switchLine('gw:' . ($name === null ? '' : (string)$name));
		$this->dirs = array();
		$this->gw = null;
		$this->gwcap = false;
		if ($name !== null) {
			$this->gw = array('name' => (string)$name, 'pair' => $prof['pair'] ?? null,
				'real' => $info['real'] ?? ($prof['real'] ?? ''), 'descr' => $info['descr'] ?? ($prof['descr'] ?? (string)$name),
				'cap' => !empty($prof['cap']), 'enable' => !empty($prof['enable']), 'since' => round($now));
			$this->gwcap = !empty($prof['cap']);
		}
		foreach (is_array($prof) ? array('down', 'up') : array() as $d) {
			$pipe = (string)($prof['pipes'][$d] ?? '');
			if ($pipe === '') {
				continue;
			}
			$v = !empty($prof['enable']) ? scg_ar_vals_kbit($prof[$d] ?? array()) : null;
			$hold = ($v === null);
			if ($hold) {
				/* nur messen: Grenzen = konfigurierte Bandbreite des Limiters */
				$bw = scg_ar_pipe_cfg_mbit($pipe) * 1000;
				$v = array('min' => $bw, 'base' => $bw, 'max' => $bw);
			}
			$x = $this->newDir($pipe, $v['min'], $v['base'], $v['max']);
			$x['hold'] = $hold;
			$lb = $this->gwLearned[$name][$d] ?? null;
			if (!$hold && !empty($this->cfg['learnbase']) && is_numeric($lb)) {
				$x['learned'] = max($x['min'], min($x['max'], floatval($lb)));
				$x['shaper'] = $x['learned'];
			}
			$this->dirs[$d] = $x;
		}
		if ($this->pname !== null) {
			$this->resolve($this->pname);
		}
		$this->sleeping = false;
		$this->capIdleSince = null;
		$this->ifLast = null;
		$this->ifRate = array();
		$this->freshStart(true);
		$new = array();
		foreach ($this->dirs as $x) {
			if (empty($x['hold'])) {
				$new[] = $x['pipe'];
			}
		}
		return array_values(array_diff($old, $new));
	}

	/* Ersatzwerte (kbit/s) einer Richtung oder null, wenn nicht vollstaendig eingetragen */
	function bkVals($d) {
		$c = $this->cfg['bk'][$d] ?? array();
		foreach (array('min', 'base', 'max') as $k) {
			if (!is_numeric($c[$k] ?? '') || floatval($c[$k]) <= 0) {
				return null;
			}
		}
		return array('min' => floatval($c['min']) * 1000, 'base' => floatval($c['base']) * 1000, 'max' => floatval($c['max']) * 1000);
	}

	/*
	 * Failover ein/aus. $if = echtes Interface der Standardroute oder null
	 * (Haupt-WAN aktiv). Mit Ersatzwerten regelt Autorate dieselben Limiter in
	 * den Grenzen der Ersatzleitung (eigene gelernte Basis), sonst pausiert die
	 * Regelung. Beim Wechsel beginnt die Bewertung frisch.
	 */
	function setFailover($if, $descr, $now) {
		$was = $this->failover;
		if ($if === null && $was === null) {
			return;
		}
		if ($if !== null && $was !== null && $was['if'] === $if) {
			return;
		}
		/* zuerst zurueck auf die Hauptwerte */
		if ($was !== null && $was['profile'] === 'backup') {
			foreach ($this->dirs as $d => &$x) {
				$this->bkLearned[$d] = round($x['learned']);
				if (isset($this->mainVals[$d])) {
					foreach (array('min', 'base', 'max', 'learned') as $k) {
						$x[$k] = $this->mainVals[$d][$k];
					}
				}
			}
			unset($x);
		}
		$this->mainVals = array();
		$this->failover = null;
		if ($if !== null) {
			$usable = true;
			foreach (array_keys($this->dirs) as $d) {
				$usable = $usable && $this->bkVals($d) !== null;
			}
			$this->failover = array('if' => $if, 'descr' => $descr, 'since' => round($now), 'profile' => $usable && $this->dirs ? 'backup' : 'paused');
			if ($this->failover['profile'] === 'backup') {
				foreach ($this->dirs as $d => &$x) {
					$this->mainVals[$d] = array('min' => $x['min'], 'base' => $x['base'], 'max' => $x['max'], 'learned' => $x['learned']);
					$bv = $this->bkVals($d);
					$x['min'] = $bv['min'];
					$x['base'] = $bv['base'];
					$x['max'] = $bv['max'];
					$lb = isset($this->bkLearned[$d]) && is_numeric($this->bkLearned[$d]) ? floatval($this->bkLearned[$d]) : $bv['base'];
					$x['learned'] = max($bv['min'], min($bv['max'], $lb));
				}
				unset($x);
			}
		}
		$this->switchLine($this->failover === null ? 'main' : 'fo:' . $this->failover['if']);
		$this->freshStart($this->failover === null || $this->failover['profile'] === 'backup');
	}

	/* Startwert der neuen Leitung sofort setzen ($setShaper), Messung frisch beginnen */
	private function freshStart($setShaper) {
		foreach ($this->dirs as $d => &$x) {
			if ($setShaper) {
				$x['shaper'] = !empty($this->cfg['learnbase']) ? $x['learned'] : $x['base'];
				$x['applied'] = null;
			}
			$x['lastBytes'] = null;
			$x['achieved'] = 0.0;
			$x['cleanSince'] = null;
			$x['lastDec'] = -1e9;
		}
		unset($x);
		$this->window = array();
		$this->bloatSince = null;
		$this->idleBloatSince = null;
		$this->lastDir = null;
		$this->owdRecent = array();
	}

	/* Stau-Bewertung frisch beginnen (z. B. wenn ein Gateway wieder online ist) */
	function clearBloat() {
		$this->window = array();
		$this->bloat = false;
		$this->bloatSince = null;
		$this->idleBloatSince = null;
		$this->lastDir = null;
		$this->owdRecent = array();
	}

	/* Durchsatz je Richtung fuer scg_ar_cap_idle: Interface-Zaehler, sonst Limiter */
	private function capRates() {
		$rates = array();
		foreach (array('down', 'up') as $d) {
			if (isset($this->ifRate[$d])) {
				$rates[$d] = array($this->ifRate[$d], isset($this->dirs[$d]) ? $this->dirs[$d]['shaper'] : null);
			} elseif (isset($this->dirs[$d]) && $this->dirs[$d]['lastBytes'] !== null) {
				$rates[$d] = array($this->dirs[$d]['achieved'], $this->dirs[$d]['shaper']);
			}
		}
		return $rates;
	}

	/* Leitung ohne nennenswerten Verkehr (Schwelle wie beim Datenvolumen)? Ohne Messwerte: nein */
	function lineIdle() {
		return scg_ar_cap_idle($this->capRates());
	}

	/*
	 * Datenvolumen: Pings schlafen nach capSleepSecs s Leerlauf (beide
	 * Richtungen unter 2 % des Limits und unter 0,5 Mbit/s, gemessen an den
	 * Interface-Zaehlern) und wachen sofort auf, sobald Verkehr da ist.
	 */
	function capUpdate($now) {
		$rates = $this->capRates();
		$was = $this->sleeping;
		list($this->sleeping, $this->capIdleSince) = scg_ar_cap_sleep($this->sleeping, $this->capIdleSince, $now, $rates, $this->capSleepSecs);
		if ($this->sleeping && !$was) {
			/* ohne Pings keine Stau-Bewertung; nach dem Aufwachen frisch beginnen */
			$this->window = array();
			$this->bloatSince = null;
			$this->idleBloatSince = null;
			$this->owdRecent = array();
		}
	}

	/* Ziel im Leerlauf: gelernte oder feste Basis */
	function idleTarget($x) {
		$m = scg_ar_idlemode($this->cfg);
		if ($m === 'limiter' && ($x['limbw'] ?? 0) > 0) {
			return max($x['min'], min($x['max'], $x['limbw']));
		}
		return $m === 'learned' ? $x['learned'] : $x['base'];
	}

	/* Zuordnung Limitername -> dummynet-Nummer */
	function resolve($pname) {
		$this->pname = $pname;
		foreach ($this->dirs as $d => &$x) {
			$x['num'] = null;
			foreach ($pname as $num => $p) {
				if ($p['name'] === $x['pipe']) {
					$x['num'] = $num;
				}
			}
		}
		unset($x);
	}

	/*
	 * Ein Regeltakt.
	 *  $pipes   = array(num => array('bw' => bit/s, 'bytes' => ...)) der Limiter
	 *  $ifbytes = array('down' => Bytes rein, 'up' => Bytes raus) am WAN-Interface
	 *             oder null; dann zaehlt der Durchsatz der Limiter.
	 * Liefert array(num => kbit) der zu setzenden Bandbreiten.
	 */
	function tick($now, $pipes, $ifbytes = null) {
		$apply = array();
		if ($this->paused) {
			/* Stau-Fenster leeren: nach dem Test beginnt die Bewertung frisch */
			$this->window = array();
			$this->bloatSince = null;
			$this->idleBloatSince = null;
		}
		/*
		 * Keine Antwort eines Regel-Ziels (alle Ziele weg, ICMP gesperrt): Ohne
		 * Messung kein Stau erkennbar. Nicht anheben und nichts lernen, sonst
		 * steigt das Limit unter Last bis zum Maximum und die gelernte Basis mit.
		 */
		if ($this->firstTick === null) {
			$this->firstTick = $now;
		}
		$this->blind = !$this->paused && !$this->sleeping && ($now - ($this->lastCtl ?? $this->firstTick)) > SCG_AR_BLIND;
		$n = $nd = $nu = $ndn = 0;
		foreach ($this->window as $e) {
			if (!$e[0]) {
				continue;
			}
			$n++;
			if ($e[3]) {
				$nd++;
				$nu += $e[1] ? 1 : 0;
				$ndn += $e[2] ? 1 : 0;
			}
		}
		$this->bloat = ($n >= $this->winbloat);
		/*
		 * Richtung: Mittel je Reflektor ueber die letzte Sekunde, davon der
		 * Median ueber alle Reflektoren. Ein einzelner Ausreisser kippt so die
		 * Entscheidung nicht. Betroffen ist eine Richtung, deren Anstieg
		 * mindestens die halbe Schwelle und ein Viertel des Ganzen ausmacht.
		 * Ohne genug Timestamp-Daten: Mehrheit der Stau-Proben im Fenster.
		 */
		$this->owdMed = $this->owdMedian($now);
		$this->bloatDir = null;
		if ($this->bloat) {
			$half = floatval($this->cfg['threshold']) / 2;
			if ($this->owdMed !== null) {
				list($mu, $md) = $this->owdMed;
				$sum = max(0.0, $mu) + max(0.0, $md);
				$up = $mu >= $half && $mu >= 0.25 * $sum;
				$down = $md >= $half && $md >= 0.25 * $sum;
				/* Beide false = kurzer Ausschlag, keine Richtung wirklich gestaut: nichts senken */
				$this->bloatDir = array('up' => $up, 'down' => $down);
			} elseif ($nd >= $this->winbloat && ($nu || $ndn)) {
				$this->bloatDir = array('up' => 2 * $nu >= $nd, 'down' => 2 * $ndn >= $nd);
			}
		}
		/*
		 * Grosser Stau: Antworten kommen spaet oder gar nicht, dann fehlen die
		 * Richtungsdaten. Statt auf "alles Ausgelastete senken" zurueckzufallen,
		 * gilt die zuletzt bestimmte Richtung noch SCG_AR_DIR_HOLD Sekunden.
		 */
		$this->dirHeld = false;
		if ($this->bloatDir !== null) {
			if ($this->bloatDir['up'] || $this->bloatDir['down']) {
				$this->lastDir = array($now, $this->bloatDir);
			}
		} elseif ($this->bloat && $this->tsmode && $this->owdMed === null && $this->lastDir !== null && $now - $this->lastDir[0] <= SCG_AR_DIR_HOLD) {
			/* nur wenn Timestamp-Daten fehlen */
			$this->bloatDir = $this->lastDir[1];
			$this->dirHeld = true;
		}
		if ($this->bloat) {
			if ($this->bloatSince === null) {
				$this->bloatSince = $now;
			}
		} else {
			$this->bloatSince = null;
		}
		$dec = floatval($this->cfg['decfactor']);
		$inc = floatval($this->cfg['incstep']) / 100;

		/* Durchsatz am Mess-Interface, unabhaengig von den Limitern (Datenvolumen: Schlafen/Aufwachen) */
		if ($ifbytes !== null) {
			if ($this->ifLast !== null && $now > $this->ifLast[0]) {
				foreach (array('down', 'up') as $d) {
					if (isset($ifbytes[$d], $this->ifLast[1][$d]) && $ifbytes[$d] >= $this->ifLast[1][$d]) {
						$this->ifRate[$d] = ($ifbytes[$d] - $this->ifLast[1][$d]) * 8 / 1000 / ($now - $this->ifLast[0]);
					}
				}
			}
			$this->ifLast = array($now, $ifbytes);
		}

		/* 1. Durchsatz und Last je Richtung */
		$active = array();
		foreach ($this->dirs as $d => &$x) {
			if ($x['num'] === null || !isset($pipes[$x['num']])) {
				$x['state'] = 'no_limiter';
				continue;
			}
			$p = $pipes[$x['num']];
			$bytes = ($ifbytes !== null && isset($ifbytes[$d])) ? $ifbytes[$d] : $p['bytes'];
			/* Erreichter Durchsatz (kbit/s), leicht geglaettet */
			if ($x['lastBytes'] !== null && $bytes >= $x['lastBytes'] && $now > $x['lastT']) {
				$rate = ($bytes - $x['lastBytes']) * 8 / 1000 / ($now - $x['lastT']);
				$x['achieved'] = 0.5 * $x['achieved'] + 0.5 * $rate;
			}
			$x['lastBytes'] = $bytes;
			$x['lastT'] = $now;

			/* Hat jemand (Filter Reload) die Bandbreite zurueckgesetzt? */
			$kernel = $p['bw'] / 1000;
			if ($x['applied'] !== null && abs($kernel - $x['applied']) > 0.02 * $x['applied']) {
				$this->resets++;
				$this->lastReset = array('t' => round($now), 'dir' => $d, 'num' => $x['num'], 'kernel' => round($kernel), 'expected' => round($x['applied']));
				$x['applied'] = null;
			}
			$x['load'] = $x['shaper'] > 0 ? $x['achieved'] / $x['shaper'] : 0;
			$active[] = $d;
		}
		unset($x);

		/*
		 * 2. Wer wird bei Stau gesenkt?
		 * Normal: jede Richtung mit mindestens 50 % Last.
		 * Liegt die Leitung weit unter dem Limit (z. B. Upload schafft nur
		 * 4 von 47 Mbit/s), erreicht keine Richtung 50 %. Haelt der Stau dann
		 * an, wird die Richtung mit der hoechsten Last gesenkt, sofern sie
		 * ueberhaupt genutzt wird: mindestens 2 % des Limits und 0,5 Mbit/s.
		 * Darunter gilt die Leitung als unbelastet (Stau kommt dann nicht von uns).
		 */
		$anyHigh = false;
		$pick = null;
		$best = -1;
		$this->idle = true;
		foreach ($active as $d) {
			$x = $this->dirs[$d];
			$l = $x['load'];
			if ($l >= 0.5) {
				$anyHigh = true;
			}
			$used = ($l >= $this->lowLoadShare && $x['achieved'] >= $this->lowLoadKbit);
			if ($used) {
				$this->idle = false;
				if ($l > $best) {
					$best = $l;
					$pick = $d;
				}
			}
		}
		$lowLoadCut = $this->bloat && !$anyHigh && $pick !== null && ($now - $this->bloatSince) >= $this->lowLoadDelay;
		/* Ohne Limiter (reine Messung ohne Richtungen) gilt die Leitung als unbelastet */
		if (!$active) {
			$this->idle = true;
		}
		if ($this->bloat && $this->idle) {
			if ($this->idleBloatSince === null) {
				$this->idleBloatSince = $now;
			}
		} else {
			$this->idleBloatSince = null;
		}

		if ($this->gwcap) {
			$this->capUpdate($now);
		}

		/* Nur messen: Durchsatz und Last sind bestimmt, Limiter bleiben unveraendert */
		$foHold = ($this->failover !== null && $this->failover['profile'] === 'paused');
		if (!$this->control || $this->paused || $foHold) {
			foreach ($active as $d) {
				$this->dirs[$d]['state'] = $this->paused ? 'paused' : ($foHold ? 'failover' : (!empty($this->dirs[$d]['hold']) ? 'gw_off' : 'monitor'));
				$this->dirs[$d]['cleanSince'] = null;
			}
			return $apply;
		}

		/* Gateway down und ohne Verkehr: Limits auf der Basis halten, nicht bewerten */
		if ($this->holdBase) {
			foreach ($active as $d) {
				$x = &$this->dirs[$d];
				$x['cleanSince'] = null;
				if (!empty($x['hold'])) {
					$x['state'] = 'gw_off';
					unset($x);
					continue;
				}
				$x['shaper'] = max($x['min'], min($x['max'], $this->idleTarget($x)));
				$x['state'] = 'gw_down';
				if ($x['applied'] === null || abs($x['shaper'] - $x['applied']) > 0.005 * $x['applied']) {
					$apply[$x['num']] = $x['shaper'];
					$x['applied'] = $x['shaper'];
				}
				unset($x);
			}
			return $apply;
		}

		/* 3. Regeln */
		foreach ($active as $d) {
			if (!empty($this->dirs[$d]['hold'])) {
				/* Modus "gateway": fuer dieses Gateway nicht geregelt */
				$this->dirs[$d]['state'] = 'gw_off';
				$this->dirs[$d]['cleanSince'] = null;
				continue;
			}
			$x = &$this->dirs[$d];
			$load = $x['load'];
			$new = $x['shaper'];
			if ($this->bloatDir !== null) {
				/*
				 * Richtung bekannt: nur die gestaute Richtung senken. Bei geringer
				 * Last wie bisher erst nach lowLoadDelay und nur, wenn sie genutzt wird.
				 */
				$used = ($load >= $this->lowLoadShare && $x['achieved'] >= $this->lowLoadKbit);
				$cut = !empty($this->bloatDir[$d]) && ($load >= 0.5 || ($used && ($now - $this->bloatSince) >= $this->lowLoadDelay));
			} else {
				$cut = $this->bloat && ($load >= 0.5 || ($lowLoadCut && $d === $pick));
			}
			if ($cut) {
				if ($now - $x['lastDec'] >= $this->decRefractory) {
					$new = max($x['min'], min($x['shaper'], $x['achieved']) * $dec);
					$this->cuts[] = array('t' => round($now, 1), 'dir' => $d, 'from' => round($x['shaper']), 'to' => round($new),
						'load' => round($load, 2), 'why' => $this->bloatDir === null ? ($load >= 0.5 ? 'load' : 'lowload') : ($this->dirHeld ? 'held' : ($this->owdMed === null ? 'window' : 'owd')),
						'owd' => $this->owdMed === null ? null : array(round($this->owdMed[0], 1), round($this->owdMed[1], 1)));
					if (count($this->cuts) > 20) {
						array_shift($this->cuts);
					}
					$x['lastDec'] = $now;
					$x['state'] = ($load >= 0.5) ? 'decrease' : 'decrease_low';
					/* Stau: die gelernte Basis faellt sofort mit, der naechste Start beginnt darunter */
					$x['learned'] = min($x['learned'], $new);
				} else {
					$x['state'] = 'bloat_wait';
				}
				if ($new <= $x['min'] && $x['shaper'] <= $x['min']) {
					$x['state'] = 'bloat_min';
				}
			} elseif ($this->bloat) {
				if ($this->bloatDir !== null && !$this->bloatDir['up'] && !$this->bloatDir['down']) {
					$x['state'] = 'bloat_unclear';
				} elseif ($this->bloatDir !== null && empty($this->bloatDir[$d])) {
					$x['state'] = 'bloat_other';
				} else {
					$x['state'] = ($this->idle) ? 'bloat_idle' : 'bloat_lowload';
				}
			} elseif ($load >= 0.75 && !$this->blind) {
				if ($now - $x['lastDec'] >= $this->incHold) {
					$new = min($x['max'], $x['shaper'] * (1 + $inc));
					$x['state'] = $new > $x['shaper'] ? 'increase' : 'max';
				} else {
					$x['state'] = 'hold';
				}
			} else {
				/* schnelle Rueckkehr (Issue #26): ~20 % der Luecke je Takt, wenige Sekunden wie cake-autorate */
				/* ohne Ping-Antworten (blind) auch unter Last nur dorthin, nie hoeher */
				$new = $x['shaper'] + ($this->idleTarget($x) - $x['shaper']) * (scg_ar_idlemode($this->cfg) === 'learned' ? 0.05 : 0.2);
				$x['state'] = $this->blind ? 'no_answer' : 'idle';
			}
			$x['shaper'] = max($x['min'], min($x['max'], $new));

			/*
			 * Basis lernen: Laeuft die Richtung ausgelastet und seit mindestens
			 * learnHold Sekunden ohne Stau, naehert sich die gelernte Basis dem
			 * aktuellen Limit an. So startet der naechste Upload/Download dort,
			 * wo die Leitung zuletzt sicher lief.
			 */
			if (!$this->bloat && !$this->blind && $load >= 0.75) {
				if ($x['cleanSince'] === null) {
					$x['cleanSince'] = $now;
				}
				if ($now - $x['cleanSince'] >= $this->learnHold && $now - $x['lastDec'] >= $this->learnHold) {
					$x['learned'] += 0.05 * ($x['shaper'] - $x['learned']);
				}
			} else {
				$x['cleanSince'] = null;
			}
			/*
			 * Rueckkehr zur Basis (Issue #25): Gab es seit recoverAfter keinen
			 * Schnitt und keinen Stau unter Last, steigt eine gelernte Basis unter
			 * der eingetragenen Basis langsam wieder dorthin. Ein Stau von vor
			 * Stunden sagt ueber die freie Leitung nichts mehr; wie cake-autorate,
			 * das bei wenig Last immer zur Basis zurueckgeht. Kurze Latenzspitzen
			 * bei wenig Last (Issue #42) und Last ohne Stau halten die Rueckkehr
			 * nur an, sie starten die Wartezeit nicht neu.
			 */
			$x['recovering'] = false;
			/* nach dem Start erst recoverAfter beobachten */
			if ($x['busyAt'] === null || ($this->bloat && $load >= 0.5)) {
				$x['busyAt'] = $now;
			}
			$x['quietSince'] = max($x['lastDec'], $x['busyAt']);
			if (!$this->bloat && $load < 0.5 && $now - $x['quietSince'] >= $this->recoverAfter) {
				$rb = min($x['max'], floatval($x['base']));
				if ($x['learned'] < $rb) {
					$dt = $x['recT'] === null ? 0.0 : max(0.0, min(5.0, $now - $x['recT']));
					$x['learned'] += ($rb - $x['learned']) * (1 - exp(-$dt / $this->recoverTau));
					if ($rb - $x['learned'] < 0.005 * $rb) {
						$x['learned'] = $rb;
					}
					$x['recovering'] = $x['learned'] < $rb;
				}
				$x['recT'] = $now;
			} else {
				$x['recT'] = null;
			}
			$x['learned'] = max($x['min'], min($x['max'], $x['learned']));

			if ($x['applied'] === null || abs($x['shaper'] - $x['applied']) > 0.005 * $x['applied']) {
				$apply[$x['num']] = $x['shaper'];
				$x['applied'] = $x['shaper'];
			}
			unset($x);
		}
		return $apply;
	}

	function status($mode, $err = '') {
		$iflat = $this->latStatus();
		$dirs = array();
		foreach ($this->dirs as $d => $x) {
			$dirs[$d] = array('pipe' => $x['pipe'], 'num' => $x['num'], 'shaper' => round($x['shaper']),
				'achieved' => round($x['achieved']), 'min' => $x['min'], 'base' => $x['base'], 'max' => $x['max'],
				'learned' => round($x['learned']), 'learnbase' => !empty($this->cfg['learnbase']),
				'state' => $x['state'], 'hold' => !empty($x['hold']), 'recovering' => !empty($x['recovering']),
				'idlemode' => scg_ar_idlemode($this->cfg), 'target' => round($this->idleTarget($x)));
		}
		$refl = array();
		$now = microtime(true);
		foreach ($this->refl as $ip => $r) {
			/* Richtungswerte nur, solange der Reflektor mit Timestamps antwortet */
			$fresh = $r['tslast'] > 0 && $r['tslast'] >= $r['last'] - 5;
			$refl[$ip] = array('rtt' => $r['rtt'] === null ? null : round($r['rtt'], 1),
				'baseline' => $r['baseline'] === null ? null : round($r['baseline'], 1),
				'delta' => $r['delta'] === null ? null : round($r['delta'], 1), 'lost' => $r['lost'],
				'role' => $r['role'], 'ts' => $r['ts'],
				'up' => ($fresh && $r['dup'] !== null) ? round($r['dup'], 1) : null,
				'down' => ($fresh && $r['ddown'] !== null) ? round($r['ddown'], 1) : null);
		}
		$n = 0;
		foreach ($this->window as $e) {
			$n += $e[0] ? 1 : 0;
		}
		return array('t' => microtime(true), 'dirs' => $dirs, 'refl' => $refl, 'bloat' => $this->bloat,
			'window' => "{$n}/" . count($this->window), 'threshold' => floatval($this->cfg['threshold']),
			'mode' => $mode, 'err' => $err, 'resets' => $this->resets, 'lastreset' => $this->lastReset, 'discarded' => $this->discarded, 'stalls' => $this->stalls,
			'source' => $this->source, 'pid' => getmypid(), 'control' => $this->control, 'paused' => $this->paused,
			'hist' => $this->hist, 'rhist' => $this->rhist, 'stats' => $this->stats(),
			'iflat' => $iflat, 'iflat_class' => $iflat ? $iflat[0]['class'] : '',
			'pingmode' => $this->tsmode ? 'ts' : 'echo', 'tsactive' => $this->tsActive($now),
			'bloatdir' => $this->bloatDir, 'ts' => $this->tsInfo,
			'owdmed' => $this->owdMed === null ? null : array(round($this->owdMed[0], 1), round($this->owdMed[1], 1)),
			'refstats' => ($this->tsmode && $this->refSamples) ? self::sampleStats($this->refSamples) : null,
			'failover' => $this->failover,
			'late' => $this->late, 'dirheld' => $this->dirHeld, 'cuts' => $this->cuts, 'pcount' => $this->pcount,
			'senderr' => (object)$this->sendErr,
			/* Modus "gateway" (0.7.0) */
			'gwmode' => $this->gwmode, 'gwactive' => $this->gw['name'] ?? null, 'gwpair' => $this->gw['pair'] ?? null,
			'gwdescr' => $this->gw['descr'] ?? null, 'gwsince' => $this->gw['since'] ?? null, 'gwenable' => $this->gw['enable'] ?? null,
			'gwcap' => $this->gwcap, 'sleeping' => $this->sleeping, 'blind' => $this->blind,
			'gwlearned' => (object)$this->gwLearnedNow(),
			/* Ein Prozess je Gateway (Issue #22) */
			'gw' => $this->gw['name'] ?? null, 'gws' => $this->gwList, 'gwstate' => $this->gwstate,
			'gwonline' => $this->gwonline, 'bind' => $this->bindAddr, 'primary' => $this->primary);
	}
}

/* ------------------------------------------------------------------ */
/* ICMP-Timestamp-Reflektoren: Liste laden, testen, auswaehlen          */
/* ------------------------------------------------------------------ */

/* Land des WAN-Anschlusses aus dem Cloudflare-Trace (loc=XX), '' wenn unbekannt */
function scg_ts_trace_country($bind = null) {
	$o = array();
	$if = ($bind !== null && $bind !== '') ? ' --interface ' . escapeshellarg($bind) : '';
	exec(escapeshellarg(SCG_AR_CURL) . ' -s -m 10' . $if . ' ' . escapeshellarg(SCG_AR_TS_TRACE) . ' 2>/dev/null', $o);
	foreach ($o as $l) {
		if (preg_match('/^loc=([A-Z]{2})\s*$/', $l, $m)) {
			return $m[1];
		}
	}
	return '';
}

/*
 * Zuletzt bestimmtes Land (zwei Buchstaben) aus den Auswahldateien: zuerst
 * die des Gateways $gw, dann die gemeinsame und die der anderen Gateways.
 * '' wenn keine Auswahl ein Land kennt.
 */
function scg_ts_known_country($gw = null) {
	$files = array(scg_ts_sel_path($gw), SCG_AR_TS_SEL);
	foreach (glob(preg_replace('/\.json$/', '_*.json', SCG_AR_TS_SEL)) ?: array() as $f) {
		$files[] = $f;
	}
	foreach (array_unique($files) as $f) {
		$j = json_decode((string)@file_get_contents($f), true);
		$c = is_array($j) ? strtoupper((string)($j['country'] ?? '')) : '';
		if (preg_match('/^[A-Z]{2}$/', $c)) {
			return $c;
		}
	}
	return '';
}

/* Oeffentliche IPv4-Adresse? */
function scg_ts_public_ip($ip) {
	return filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4 | FILTER_FLAG_NO_PRIV_RANGE | FILTER_FLAG_NO_RES_RANGE) !== false;
}

/*
 * Liest die CSV-Liste aus $fh und behaelt eine Zufallsauswahl: bevorzugt das
 * Land $country; gibt es dort zu wenige, kommt dieselbe Teilregion dazu,
 * notfalls die ganze Welt. Liefert array('src' => country|subregion|world,
 * 'total' => Zeilen gelesen, 'rows' => array(array(ip, offset, beschreibung, ort), ...)).
 */
function scg_ts_filter_csv($fh, $country, $keep = 3000) {
	$country = strtoupper((string)$country);
	$col = array('reflector_ip' => 0, 'ip_version' => 1, 'offset' => 2, 'description' => 3, 'country_code' => 4,
		'sub_region' => 6, 'city' => 10);
	$hdr = fgetcsv($fh, 0, ',', '"', '');
	if (is_array($hdr)) {
		foreach ($hdr as $i => $name) {
			$name = trim((string)$name);
			if (isset($col[$name])) {
				$col[$name] = $i;
			}
		}
	}
	$own = array();
	$sub = array();      /* Teilregion => Zufallsauswahl */
	$seenSub = array();
	$world = array();
	$nOwn = $nWorld = $total = 0;
	$mySub = null;
	$res = function (&$list, &$n, $row, $k) {
		$n++;
		if (count($list) < $k) {
			$list[] = $row;
		} else {
			$j = mt_rand(0, $n - 1);
			if ($j < $k) {
				$list[$j] = $row;
			}
		}
	};
	while (($r = fgetcsv($fh, 0, ',', '"', '')) !== false) {
		if (!is_array($r) || count($r) < 5) {
			continue;
		}
		$total++;
		$ip = trim((string)($r[$col['reflector_ip']] ?? ''));
		if (($r[$col['ip_version']] ?? '4') !== '4' || !scg_ts_public_ip($ip)) {
			continue;
		}
		$row = array($ip, is_numeric($r[$col['offset']] ?? '') ? (int)$r[$col['offset']] : 0,
			substr((string)($r[$col['description']] ?? ''), 0, 60), substr((string)($r[$col['city']] ?? ''), 0, 40));
		$cc = strtoupper(trim((string)($r[$col['country_code']] ?? '')));
		$sr = (string)($r[$col['sub_region']] ?? '');
		$res($world, $nWorld, $row, $keep);
		if (!isset($sub[$sr])) {
			$sub[$sr] = array();
			$seenSub[$sr] = 0;
		}
		$res($sub[$sr], $seenSub[$sr], $row, 500);
		if ($country !== '' && $cc === $country) {
			$mySub = $sr;
			$res($own, $nOwn, $row, $keep);
		}
	}
	if (count($own) >= 50) {
		return array('src' => 'country', 'total' => $total, 'rows' => $own);
	}
	if ($mySub !== null && count($sub[$mySub]) >= 50) {
		$ips = array();
		foreach ($own as $row) {
			$ips[$row[0]] = true;
		}
		foreach ($sub[$mySub] as $row) {
			if (!isset($ips[$row[0]])) {
				$own[] = $row;
			}
		}
		return array('src' => 'subregion', 'total' => $total, 'rows' => $own);
	}
	return array('src' => 'world', 'total' => $total, 'rows' => $world);
}

/* Kandidaten fuer $country: aus dem Zwischenspeicher oder frisch geladen (woechentlich) */
function scg_ts_candidates($country, $force = false) {
	$old = json_decode((string)@file_get_contents(SCG_AR_TS_CAND), true);
	$fresh = is_array($old) && ($old['country'] ?? null) === $country && !empty($old['rows']) &&
		($old['t'] ?? 0) > time() - SCG_AR_TS_CAND_AGE;
	if ($fresh && !$force) {
		return $old;
	}
	$cmd = escapeshellarg(SCG_AR_CURL) . ' -s -f -L -m 300 --max-filesize 100000000 ' . escapeshellarg(SCG_AR_TS_URL) . ' 2>/dev/null';
	$fh = @popen($cmd, 'r');
	$data = null;
	if ($fh) {
		$f = scg_ts_filter_csv($fh, $country);
		pclose($fh);
		if (!empty($f['rows'])) {
			$data = array('t' => time(), 'country' => $country, 'src' => $f['src'], 'total' => $f['total'], 'rows' => $f['rows']);
			/* eigener Zwischenname: Auswahlen mehrerer Gateways koennen gleichzeitig laufen */
			$tmp = SCG_AR_TS_CAND . '.' . getmypid() . '.tmp';
			@file_put_contents($tmp, json_encode($data));
			@rename($tmp, SCG_AR_TS_CAND);
		}
	}
	/* Download gescheitert: alte Liste weiter verwenden */
	return $data ?? (is_array($old) && !empty($old['rows']) ? $old : null);
}

/*
 * Bewertung der Testantworten: $res = ip => array('rtt' => array(ms, ...), 'valid' => n gueltige
 * Timestamps, 'up' => array(Hinweg inkl. Uhrenversatz, ...)).
 * Gut ist, wer mindestens 2 Antworten mit gueltiger Zeit lieferte und dessen
 * Uhr dabei gleichmaessig lief (Hinweg schwankt nicht staerker als die RTT).
 * Rang nach Median-RTT plus Schwankung. Bevorzugt verschiedene /16-Netze.
 * Liefert array('chosen' => array(ip, ...), 'spare' => array(ip, ...), 'score' => ip => ms).
 */
function scg_ts_rank($res, $count = SCG_AR_TS_COUNT, $spares = 16) {
	$score = array();
	foreach ($res as $ip => $r) {
		$rt = $r['rtt'] ?? array();
		if (count($rt) < 2 || ($r['valid'] ?? 0) < 2) {
			continue;
		}
		$up = $r['up'] ?? array();
		if (count($up) >= 2 && (max($up) - min($up)) > (max($rt) - min($rt)) + 5) {
			continue;
		}
		sort($rt);
		$med = $rt[intdiv(count($rt), 2)];
		$score[$ip] = round($med + ($rt[count($rt) - 1] - $rt[0]), 2);
	}
	asort($score);
	$chosen = array();
	$net = array();
	foreach (array_keys($score) as $ip) {
		$n16 = implode('.', array_slice(explode('.', $ip), 0, 2));
		if (count($chosen) < $count && !isset($net[$n16])) {
			$chosen[] = $ip;
			$net[$n16] = true;
		}
	}
	foreach (array_keys($score) as $ip) {
		if (count($chosen) < $count && !in_array($ip, $chosen, true)) {
			$chosen[] = $ip;
		}
	}
	$spare = array();
	foreach (array_keys($score) as $ip) {
		if (count($spare) < $spares && !in_array($ip, $chosen, true)) {
			$spare[] = $ip;
		}
	}
	return array('chosen' => $chosen, 'spare' => $spare, 'score' => $score);
}

/*
 * Verlustreiche Reflektoren: $win = ip => array(gesendet, beantwortet) im
 * letzten Pruefzeitraum (alle Autorate-Ziele, auch Echo-Ziele), $cand = die
 * pruefbaren Reflektoren. Ersetzt wird, wer bei mindestens 100 Pings ueber
 * 10 % verliert und mehr als das Doppelte des Medians aller Ziele plus
 * 5 Prozentpunkte. Liefert ip => array(Verlust %, Median %).
 */
function scg_ar_lossy($win, $cand) {
	$loss = array();
	foreach ($win as $ip => $w) {
		if ($w[0] >= 100) {
			$loss[$ip] = 100.0 * max(0, $w[0] - $w[1]) / $w[0];
		}
	}
	if (count($loss) < 3) {
		return array();
	}
	$v = array_values($loss);
	sort($v);
	$n = count($v);
	$med = ($n % 2) ? $v[intdiv($n, 2)] : ($v[$n / 2 - 1] + $v[$n / 2]) / 2;
	$out = array();
	foreach ($cand as $ip) {
		if (isset($loss[$ip]) && $loss[$ip] > 10 && $loss[$ip] > 2 * $med + 5) {
			$out[$ip] = array($loss[$ip], $med);
		}
	}
	return $out;
}

/*
 * Grundlatenz-Ausreisser: $bases = ip => Grundlatenz (ms). Ersetzt wird, wer
 * mehr als 30 ms ueber dem Median der anderen liegt (mindestens 3 Werte).
 * Liefert ip => array(Grundlatenz, Median der anderen).
 */
function scg_ar_base_outliers($bases) {
	if (count($bases) < 3) {
		return array();
	}
	$out = array();
	foreach ($bases as $ip => $b) {
		$o = $bases;
		unset($o[$ip]);
		$v = array_values($o);
		sort($v);
		$n = count($v);
		$med = ($n % 2) ? $v[intdiv($n, 2)] : ($v[$n / 2 - 1] + $v[$n / 2]) / 2;
		if ($b > $med + 30) {
			$out[$ip] = array($b, $med);
		}
	}
	return $out;
}

/* Ausgeschlossene Reflektoren der Auswahl (7 Tage gueltig) */
function scg_ts_excluded($sel) {
	$out = array();
	foreach ((array)($sel['exclude'] ?? array()) as $ip => $t) {
		if ($t > time() - 7 * 86400) {
			$out[] = $ip;
		}
	}
	return $out;
}

/*
 * Auswahldatei: im Modus "gateway" eine je Gateway
 * (/var/db/scg_ts_reflectors_<Gateway>.json), sonst die gemeinsame.
 */
function scg_ts_sel_path($gw = null) {
	if ($gw === null || $gw === '') {
		return SCG_AR_TS_SEL;
	}
	$san = substr(preg_replace('/[^A-Za-z0-9_.-]/', '_', (string)$gw), 0, 64);
	return preg_replace('/\.json$/', '_' . $san . '.json', SCG_AR_TS_SEL);
}

/* Auswahl atomar schreiben */
function scg_ts_sel_write($sel, $gw = null) {
	$f = scg_ts_sel_path($gw);
	@file_put_contents($f . '.tmp', json_encode($sel));
	@rename($f . '.tmp', $f);
}

/* Aktuelle Reflektoren, Ersatz und neu ausgeschlossene in der Auswahldatei speichern */
function scg_ts_selection_store($used, $spare, $exclude, $gw = null) {
	$sel = scg_ts_selection($gw);
	if (!$sel) {
		return;
	}
	$info = array();
	foreach (array_merge($sel['chosen'] ?? array(), $sel['spare'] ?? array()) as $c) {
		$info[$c['ip']] = $c;
	}
	$row = function ($ip) use ($info) {
		return $info[$ip] ?? array('ip' => $ip, 'rtt' => null, 'descr' => '', 'city' => '');
	};
	$sel['chosen'] = array_map($row, array_values($used));
	$sel['spare'] = array_map($row, array_values($spare));
	$ex = array();
	foreach ((array)($sel['exclude'] ?? array()) as $ip => $t) {
		if ($t > time() - 7 * 86400) {
			$ex[$ip] = $t;
		}
	}
	foreach ($exclude as $ip) {
		$ex[$ip] = time();
	}
	$sel['exclude'] = $ex;
	scg_ts_sel_write($sel, $gw);
}

/* Timestamp-Antwort brauchbar? Standardzeit (geprueft im Pinger) und Sendezeit nicht vor Empfangszeit */
function scg_ts_valid($ts) {
	if ($ts === null) {
		return false;
	}
	$hold = scg_ts_diff($ts[2], $ts[1]);
	return $hold >= 0 && $hold <= 1000;
}

/* Laeuft eine Auswahl? Eine Sperre je Gateway: Auswahlen verschiedener Gateways laufen parallel (eigene Adressen) */
function scg_ts_select_running($gw = null) {
	$pid = intval(@file_get_contents(scg_ar_gw_path(SCG_AR_TS_LOCK, $gw)));
	if ($pid <= 0) {
		return false;
	}
	exec('/bin/kill -0 ' . $pid . ' 2>/dev/null', $o, $rc);
	return $rc == 0;
}

/* Auswahl im Hintergrund starten (Dienst, Einstellungsseite) */
function scg_ts_spawn_select($gw = null) {
	if (scg_ts_select_running($gw)) {
		return;
	}
	$arg = ($gw === null || $gw === '') ? '' : ' gw ' . escapeshellarg((string)$gw);
	exec('/usr/local/bin/php -f /usr/local/pkg/shaperclassgen_autorate.php select' . $arg . ' > /dev/null 2>&1 &');
}

/*
 * Reflektoren auswaehlen: Land bestimmen, Liste laden, SCG_AR_TS_PROBE
 * zufaellige Kandidaten dreimal anfragen, die besten behalten.
 * Ergebnis in SCG_AR_TS_SEL (Modus "gateway": Datei je Gateway); liefert es
 * auch zurueck. $want = Gateway (Modus "gateway"), null = das der Standardroute.
 */
function scg_ts_select($force_list = false, $want = null) {
	$lock = scg_ar_gw_path(SCG_AR_TS_LOCK, $want);
	if (scg_ts_select_running($want)) {
		return null;
	}
	@file_put_contents($lock, (string)getmypid());
	$cfg = scg_ar_settings();
	/*
	 * Nur ueber das gemessene WAN auswaehlen. Laeuft die Standardroute gerade
	 * ueber eine Ersatzleitung (Failover), wuerden Liste und Testpings deren
	 * Datenvolumen kosten und Reflektoren nach deren Laufzeiten gewaehlt.
	 * Modus "gateway": Auswahl je Gateway ohne Datenvolumen-Grenze; die
	 * Testpings gehen von der Adresse des Gateways aus (unabhaengig von der
	 * Standardroute).
	 */
	$def = scg_ar_default_iface();
	$gw = $want;
	$bind = null;
	$skip = scg_ts_select_skip($cfg, $def, $gw, null, $bind);
	if ($skip !== null) {
		$old = scg_ts_selection($gw) ?: array('t' => 0, 'chosen' => array(), 'spare' => array(), 'tested' => 0, 'answered' => 0, 'country' => '', 'src' => '');
		$old['err'] = $skip;
		scg_ts_sel_write($old, $gw);
		@unlink($lock);
		return $old;
	}
	$out = array('t' => time(), 'country' => '', 'src' => '', 'tested' => 0, 'answered' => 0,
		'chosen' => array(), 'spare' => array(), 'err' => '', 'wan' => $def);
	if ($gw !== null) {
		$out['gw'] = $gw;
		$out['wan'] = scg_gateways()[$gw]['real'] ?? $def;
		$out['bind'] = $bind;
	}
	$country = strtoupper(trim((string)$cfg['ts_country']));
	if ($country === '') {
		$country = scg_ts_trace_country($bind);
		$out['country_auto'] = true;
		if ($country === '') {
			/* Abfrage gescheitert (z. B. kurzer Aussetzer): Land der letzten Auswahl dieses oder eines anderen Gateways */
			$country = scg_ts_known_country($gw);
			if ($country !== '') {
				$out['country_from'] = 'previous';
			}
		}
	}
	$out['country'] = $country;
	$cand = scg_ts_candidates($country, $force_list);
	$pinger = new SCGPingerSocket($bind);
	if (!$cand) {
		$out['err'] = 'list download failed';
	} elseif (!$pinger->ok) {
		$out['err'] = $pinger->err;
	} else {
		$out['src'] = $cand['src'];
		$prev = scg_ts_selection($gw);
		$ex = $prev ? scg_ts_excluded($prev) : array();
		$rows = array();
		foreach ($cand['rows'] as $row) {
			if (!in_array($row[0], $ex, true)) {
				$rows[] = $row;
			}
		}
		if ($prev) {
			$out['exclude'] = array_intersect_key((array)($prev['exclude'] ?? array()), array_flip($ex));
		}
		shuffle($rows);
		$rows = array_slice($rows, 0, SCG_AR_TS_PROBE);
		$info = array();
		$res = array();
		foreach ($rows as $row) {
			$info[$row[0]] = $row;
			$res[$row[0]] = array('rtt' => array(), 'valid' => 0, 'up' => array());
		}
		$collect = function ($us) use ($pinger, &$res, $info) {
			foreach ($pinger->receive($us) as $a) {
				if (!isset($res[$a[0]])) {
					continue;
				}
				$res[$a[0]]['rtt'][] = $a[1];
				if (scg_ts_valid($a[4] ?? null)) {
					$res[$a[0]]['valid']++;
					$res[$a[0]]['up'][] = scg_ts_owd($a[4])[0];
				}
			}
		};
		for ($round = 0; $round < 3; $round++) {
			foreach (array_keys($res) as $ip) {
				$pinger->sendTs($ip);
				$collect(10000);
			}
		}
		$end = microtime(true) + 1.5;
		while (microtime(true) < $end) {
			$collect(100000);
		}
		$out['tested'] = count($res);
		foreach ($res as $r) {
			$out['answered'] += $r['valid'] > 0 ? 1 : 0;
		}
		$rk = scg_ts_rank($res, 12, 16);
		/*
		 * Zweite Stufe: die 12 besten 20 s lang mit der echten Rate (5/s je
		 * Reflektor) anfragen. Wer dabei ueber 5 % verliert oder ungueltige
		 * Zeiten liefert, faellt heraus. Die drei kurzen Runden oben finden
		 * Hosts nicht, die bei Dauerlast Antworten verlieren.
		 */
		/*
		 * In Gruppen zu SCG_AR_TS_COUNT Reflektoren, je 10 s: so viele
		 * Anfragen gleichzeitig wie spaeter im Dienst. Alle 12 auf einmal
		 * (60/s) verloren ueber manche Mobilfunk-Leitungen allein durch die
		 * Rate Antworten. Daneben die Echo-Ziele 1/s: verliert die Leitung
		 * selbst, darf ein Reflektor entsprechend mehr verlieren.
		 */
		$long = array();
		foreach ($rk['chosen'] as $ip) {
			$long[$ip] = array('rtt' => array(), 'valid' => 0, 'up' => array(), 'sent' => 0);
		}
		$echo = array();
		foreach (scg_ar_iplist($cfg['reflectors'] ?? '') as $eip) {
			if (!isset($long[$eip])) {
				$echo[$eip] = array(0, 0);
			}
		}
		$take = function ($a) use (&$long, &$echo) {
			if (isset($long[$a[0]]) && ($a[4] ?? null) !== null) {
				$long[$a[0]]['rtt'][] = $a[1];
				if (scg_ts_valid($a[4])) {
					$long[$a[0]]['valid']++;
					$long[$a[0]]['up'][] = scg_ts_owd($a[4])[0];
				}
			} elseif (isset($echo[$a[0]]) && ($a[4] ?? null) === null) {
				$echo[$a[0]][1]++;
			}
		};
		foreach (array_chunk(array_keys($long), SCG_AR_TS_COUNT) as $group) {
			$end = microtime(true) + 10;
			$next = microtime(true);
			$enext = microtime(true);
			while (microtime(true) < $end) {
				if (microtime(true) >= $next) {
					foreach ($group as $ip) {
						$pinger->sendTs($ip);
						$long[$ip]['sent']++;
					}
					$next += 0.2;
				}
				if (microtime(true) >= $enext) {
					foreach (array_keys($echo) as $eip) {
						$pinger->send($eip);
						$echo[$eip][0]++;
					}
					$enext += 1.0;
				}
				foreach ($pinger->receive(20000) as $a) {
					$take($a);
				}
			}
		}
		$t0 = microtime(true);
		while (microtime(true) < $t0 + 1.5) {
			foreach ($pinger->receive(100000) as $a) {
				$take($a);
			}
		}
		/* Verlust der Leitung selbst (Echo-Ziele): Schwelle = 5 % plus dieser Verlust */
		$es = array_sum(array_column($echo, 0));
		$eloss = $es ? 100.0 * max(0, $es - array_sum(array_column($echo, 1))) / $es : 0.0;
		$lim = 5.0 + $eloss;
		$out['longlimit'] = round($lim, 1);
		$kept = array();
		$out['longtest'] = array();
		foreach ($long as $ip => $l) {
			$loss = $l['sent'] ? 100.0 * max(0, $l['sent'] - $l['valid']) / $l['sent'] : 100.0;
			$out['longtest'][$ip] = round($loss, 1);
			if ($loss <= $lim) {
				$kept[$ip] = $l;
			}
		}
		$rk = scg_ts_rank($kept);
		$desc = function ($ip) use ($info, $rk) {
			return array('ip' => $ip, 'rtt' => $rk['score'][$ip] ?? null, 'descr' => $info[$ip][2] ?? '', 'city' => $info[$ip][3] ?? '');
		};
		$out['chosen'] = array_map($desc, $rk['chosen']);
		$out['spare'] = array_map($desc, $rk['spare']);
		if (!$out['chosen']) {
			$ll = $out['longtest'] ? min($out['longtest']) : null;
			$out['err'] = $out['answered'] > 0 ? sprintf('all candidates lost more than %.0f %% in the 10 s test (best %s %%; line congested?), old selection kept',
				$lim, $ll === null ? '-' : $ll) : 'no reflector answered';
		}
	}
	/* Keine brauchbare Auswahl: alte behalten, nur Zeit und Fehler vermerken */
	$old = scg_ts_selection($gw);
	if (!$out['chosen'] && is_array($old) && !empty($old['chosen'])) {
		$old['err'] = $out['err'];
		$old['t'] = $out['t'];
		/* Werte des gescheiterten Tests zur Diagnose behalten */
		$old['failed'] = array_intersect_key($out, array_flip(array('country', 'src', 'tested', 'answered', 'longtest', 'longlimit')));
		$out = $old;
	}
	scg_ts_sel_write($out, $gw);
	@unlink($lock);
	return $out;
}

/*
 * Darf jetzt ausgewaehlt werden? null = ja, sonst der Grund (Text fuer die
 * Auswahldatei). Einzel-Modus: Standardroute ueber ein anderes physisches
 * WAN = Failover ($gw wird null). Modus "gateway": $gw = gewuenschtes Gateway
 * (null = das der Standardroute, wird gesetzt); ausgelassen bei Datenvolumen-
 * Grenze, wenn pfSense das Gateway als down meldet oder sein Interface keine
 * IPv4-Adresse hat. $bind = Absenderadresse der Testpings (Adresse des Gateways).
 * VPN-Tunnel als Standardroute laufen ueber das WAN und zaehlen nicht.
 */
function scg_ts_select_skip($cfg, $def, &$gw, $s = null, &$bind = null) {
	$s = $s ?? scg_load_settings();
	$want = $gw;
	$gw = null;
	$bind = null;
	if (!scg_ar_gwmode($s)) {
		$wan = scg_ar_wan($cfg);
		if ($wan && $def !== null && $def !== $wan[1] && !scg_if_is_tunnel($def)) {
			return "default route via {$def} instead of {$wan[1]}, selection skipped";
		}
		return null;
	}
	$gw = ($want !== null && $want !== '') ? (string)$want : scg_ar_gw_active($s, $def);
	if ($gw === null) {
		return 'no active gateway, selection skipped';
	}
	$g = scg_gateways()[$gw] ?? null;
	if ($g === null) {
		return "gateway {$gw} does not exist, selection skipped";
	}
	if (scg_gw_cap($s, $gw)) {
		return "gateway {$gw} has a data cap, selection skipped";
	}
	if ((scg_gw_status()[$gw] ?? 'unknown') === 'down') {
		return "gateway {$gw} is down, selection skipped";
	}
	$bind = scg_ar_if_ipv4($g['real']);
	if ($bind === null) {
		return "gateway {$gw} has no IPv4 address on {$g['real']}, selection skipped";
	}
	return null;
}

/* Letzte Auswahl (fuer Dienst und Einstellungsseite); $gw = Gateway im Modus "gateway" */
function scg_ts_selection($gw = null) {
	$j = json_decode((string)@file_get_contents(scg_ts_sel_path($gw)), true);
	return is_array($j) ? $j : null;
}

/* Langzeitverlauf auf SCG_AR_LONG_HOURS kuerzen */
function scg_ar_long_prune($gw = null) {
	$f = scg_ar_gw_path(SCG_AR_LONG, $gw);
	$lim = time() - SCG_AR_LONG_HOURS * 3600;
	$keep = array();
	foreach (scg_ar_long_read($lim, $gw) as $r) {
		$keep[] = json_encode($r);
	}
	@file_put_contents($f . '.tmp', $keep ? implode("\n", $keep) . "\n" : '');
	@rename($f . '.tmp', $f);
}

/* Minutenwerte seit $since; $gw = Verlauf eines Gateways (Modus "gateway") */
function scg_ar_long_read($since, $gw = null) {
	$out = array();
	$fh = @fopen(scg_ar_gw_path(SCG_AR_LONG, $gw), 'r');
	if (!$fh) {
		return $out;
	}
	while (($l = fgets($fh)) !== false) {
		$r = scg_ar_long_row(json_decode($l, true));
		if ($r !== null && $r['t'] >= $since) {
			$out[] = $r;
		}
	}
	fclose($fh);
	return $out;
}

/*
 * Eine Zeile des Minutenverlaufs pruefen: kaputte Zeilen (abgebrochenes
 * Schreiben, falsche Typen) werden verworfen bzw. um ungueltige Teile
 * gekuerzt, damit der Graph nicht an einer einzigen Zeile scheitert.
 */
function scg_ar_long_row($r) {
	if (!is_array($r) || !isset($r['t']) || !is_numeric($r['t'])) {
		return null;
	}
	$num = function ($v, $null_ok) {
		return ($null_ok && $v === null) || is_int($v) || is_float($v);
	};
	$r['t'] = (int)$r['t'];
	if (isset($r['l'])) {
		$l = $r['l'];
		$ok = is_array($l) && count($l) >= 7 && $num($l[4] ?? null, false) && $num($l[5] ?? null, false);
		foreach (array(0, 1, 2, 3, 6) as $i) {
			$ok = $ok && $num($l[$i] ?? null, true);
		}
		if (!$ok) {
			unset($r['l']);
		}
	}
	foreach (array('d', 'u') as $k) {
		if (isset($r[$k]) && !(is_array($r[$k]) && count($r[$k]) >= 3 && $num($r[$k][0] ?? null, false) && $num($r[$k][1] ?? null, false) && $num($r[$k][2] ?? null, false))) {
			unset($r[$k]);
		}
	}
	if (isset($r['mx']) && !is_array($r['mx'])) {
		unset($r['mx']);
	}
	return $r;
}

/*
 * Verlauf fuer den Graphen: hoechstens ~720 Punkte, laengere Zeitraeume
 * werden zu Bloecken zusammengefasst (Mittel der Mittel, Min/Max/P95 der Extreme).
 */
function scg_ar_long_series($hours, $gw = null) {
	$hours = max(1, min(SCG_AR_LONG_HOURS, (int)$hours));
	$rows = scg_ar_long_read(time() - $hours * 3600, $gw);
	$bucket = max(60, (int)(ceil($hours * 60 / 720) * 60));
	if ($bucket == 60) {
		return array('bucket' => 60, 'rows' => $rows);
	}
	$out = array();
	$cur = null;
	$flush = function() use (&$cur, &$out) {
		if ($cur === null) {
			return;
		}
		$r = array('t' => $cur['t']);
		if ($cur['la']) {
			$r['l'] = array(min($cur['lmin']), round(array_sum($cur['la']) / count($cur['la']), 1), max($cur['lmax']),
				max($cur['lp']), $cur['lost'], $cur['n'], $cur['base']);
		} elseif ($cur['lost']) {
			$r['l'] = array(null, null, null, null, $cur['lost'], $cur['n'], $cur['base']);
		}
		foreach (array('d', 'u') as $k) {
			if ($cur[$k]) {
				$c = count($cur[$k]);
				$r[$k] = array((int)round(array_sum(array_column($cur[$k], 0)) / $c), (int)round(array_sum(array_column($cur[$k], 1)) / $c),
					max(array_column($cur[$k], 2)));
			}
		}
		$r['mx'] = $cur['mx'];
		if ($cur['p']) {
			$r['p'] = 1;
		}
		$out[] = $r;
		$cur = null;
	};
	foreach ($rows as $r) {
		$b = (int)(floor($r['t'] / $bucket) * $bucket);
		if ($cur !== null && $cur['t'] != $b) {
			$flush();
		}
		if ($cur === null) {
			$cur = array('t' => $b, 'la' => array(), 'lmin' => array(), 'lmax' => array(), 'lp' => array(), 'lost' => 0, 'n' => 0,
				'base' => null, 'd' => array(), 'u' => array(), 'mx' => array(), 'p' => false);
		}
		if (isset($r['l'])) {
			$l = $r['l'];
			if ($l[1] !== null) {
				$cur['la'][] = $l[1];
				$cur['lmin'][] = $l[0];
				$cur['lmax'][] = $l[2];
				$cur['lp'][] = $l[3];
			}
			$cur['lost'] += $l[4];
			$cur['n'] += $l[5];
			if ($l[6] !== null) {
				$cur['base'] = $l[6];
			}
		}
		foreach (array('d', 'u') as $k) {
			if (isset($r[$k])) {
				$cur[$k][] = $r[$k];
			}
		}
		if (isset($r['mx'])) {
			$cur['mx'] = array_merge($cur['mx'], $r['mx']);
		}
		if (!empty($r['p'])) {
			$cur['p'] = true;
		}
	}
	$flush();
	return array('bucket' => $bucket, 'rows' => $out);
}

/* ------------------------------------------------------------------ */
/* Hauptschleife des Dienstes                                          */
/* ------------------------------------------------------------------ */

/*
 * Dienst: Einzel-Modus = eine Schleife (scg_ar_loop); Modus "gateway" =
 * Elternprozess, der je Gateway einen Prozess startet (scg_ar_run_parent).
 */
function scg_ar_run() {
	$cfg = scg_ar_settings();
	if (empty($cfg['enable']) && empty($cfg['monitor'])) {
		return 0;
	}
	if (scg_ar_gwmode()) {
		return scg_ar_run_parent($cfg);
	}
	return scg_ar_loop($cfg);
}

/* Prozess eines Gateways (Modus "gateway"), gestartet vom Elternprozess $ppid */
function scg_ar_run_gw($name, $ppid) {
	$cfg = scg_ar_settings();
	if ((empty($cfg['enable']) && empty($cfg['monitor'])) || !scg_ar_gwmode() || !isset(scg_gateways()[$name])) {
		return 0;
	}
	return scg_ar_loop($cfg, (string)$name, (int)$ppid);
}

/* Lebt der Elternprozess noch? (ohne Elternprozess, z. B. von Hand gestartet: ja) */
function scg_ar_parent_alive($ppid) {
	if ((int)$ppid <= 1) {
		return true;
	}
	if (function_exists('posix_getppid')) {
		return posix_getppid() === (int)$ppid;
	}
	return scg_ar_pid_alive($ppid);
}

/* Signal an einen Prozess */
function scg_ar_kill($pid, $sig = 15) {
	if ((int)$pid <= 1) {
		return;
	}
	if (function_exists('posix_kill')) {
		@posix_kill((int)$pid, (int)$sig);
	} else {
		exec('/bin/kill -' . (int)$sig . ' ' . (int)$pid . ' 2>/dev/null');
	}
}

/*
 * Regelschleife. $gwname = null: Einzel-Modus. Sonst Prozess eines Gateways
 * (Modus "gateway", Issue #22): Limiter-Paar und Profil dieses Gateways, eigene
 * Status-/Gedaechtnis-/Verlaufsdateien, Pings von der Adresse des Gateways,
 * endet, wenn der Elternprozess $ppid nicht mehr da ist.
 */
function scg_ar_loop($cfg, $gwname = null, $ppid = 0) {
	$child = ($gwname !== null);
	$gwmode = $child;
	$saved = scg_ar_mem_load($gwname);
	$memf = scg_ar_gw_path(SCG_AR_BASELINE, $gwname);
	$statf = scg_ar_gw_path(SCG_AR_STATUS, $gwname);
	$longf = scg_ar_gw_path(SCG_AR_LONG, $gwname);
	$sset = scg_load_settings();
	$ar = new SCGAutorate($cfg, $saved, $child);
	$ips = array_keys($ar->refl);
	/* Echo-Ziele: Latenz je Interface pingt immer diese (Probe-Regeln passen auf Echo) */
	$echo_ips = $ar->echoIps;
	$wan = null;
	$next_baseline = microtime(true) + 60;
	/* Prozess je Gateway: Gateway fest, Interfaces des Paars, Absenderadresse */
	$bind = null;
	$gw_real = array();
	$gw_descr = array();
	$gw_entry = null;
	if ($child) {
		$gw_entry = scg_ar_gw_child_entry($cfg, $sset, $gwname);
		$gwinfo = scg_gateways();
		list($pname) = scg_dn_names();
		$ar->resolve($pname);
		$ar->setGateway($gwname, $gw_entry['prof'], $gwinfo[$gwname] ?? null, microtime(true));
		$ar->gwList = array_values($gw_entry['gws']);
		foreach ($ar->gwList as $g) {
			if (!empty($gwinfo[$g]['real'])) {
				$gw_real[$g] = $gwinfo[$g]['real'];
				$gw_descr[$g] = $gwinfo[$g]['descr'] ?? $gwinfo[$g]['real'];
			}
		}
		$bind = scg_ar_if_ipv4($gw_real[$gwname] ?? '');
		$ar->bindAddr = $bind;
	}
	$pinger = new SCGPingerSocket($bind);
	if (!$pinger->ok) {
		$err = $pinger->err;
		$pinger = new SCGPingerProc($ips, intval($cfg['interval']), $bind);
		$pinger->err = $err;
	}
	syslog(LOG_NOTICE, "ShaperClassGen Autorate started (pinger: {$pinger->mode})" . ($gwname !== null ? " for gateway {$gwname}" : ""));
	/* Gateway-Prozess: SIGTERM (Elternprozess beendet ihn) = eigene Limiter zuruecksetzen */
	$stop = false;
	if ($child && function_exists('pcntl_async_signals') && function_exists('pcntl_signal')) {
		pcntl_async_signals(true);
		pcntl_signal(SIGTERM, function () use (&$stop) {
			$stop = true;
		});
	}
	/* ICMP-Timestamp: braucht den Raw-Socket; feste Liste oder automatische Auswahl */
	$ts_on = $ar->tsmode && $pinger->mode === 'socket';
	$ts_manual = scg_ar_iplist($cfg['ts_manual'] ?? '');
	$ts_used = array();
	$ts_spare = array();
	$ts_sel_mtime = null;
	$ts_next_spawn = 0;
	$ts_wait_logged = false;
	$ts_lossnap = array();
	/* Failover: Standardroute alle 5 s pruefen, Wechsel erst nach 2 gleichen Ergebnissen */
	$fo_next = 0;
	$aqm_st = array();
	$fo_cand = null;
	$fo_count = 0;
	$cur_iv = null;
	$next_rot0 = microtime(true) + SCG_AR_LAT_ROTATE;
	/* Reflektoren erst nach einer Minute bewerten (Start, Grundlatenzen) */
	$ts_health_after = microtime(true) + 60;
	if ($ar->tsmode && !$ts_on) {
		$ar->tsInfo = array('src' => 'none', 'err' => 'ICMP timestamps need the PHP sockets extension');
	}

	$interval = intval($cfg['interval']) / 1000;
	/* Ziele neu setzen: neue bekommen einen Ping-Termin, entfernte keinen mehr */
	$set_ts = function ($list) use ($ar, &$next_ping, &$interval) {
		$ar->setTsReflectors($list);
		$i = 0;
		foreach (array_keys($ar->refl) as $ip) {
			if (!isset($next_ping[$ip])) {
				$next_ping[$ip] = microtime(true) + $interval * $i++ / max(1, count($ar->refl));
			}
		}
		foreach (array_keys($next_ping) as $ip) {
			if (!isset($ar->refl[$ip])) {
				unset($next_ping[$ip]);
			}
		}
	};
	$tick = intval($cfg['tick']) / 1000;
	$next_ping = array();
	$i = 0;
	foreach ($ips as $ip) {
		/* Ziele zeitlich versetzt anpingen */
		$next_ping[$ip] = microtime(true) + $interval * $i++ / max(1, count($ips));
	}
	$next_tick = microtime(true) + $tick;
	$next_resolve = 0;
	$next_status = 0;
	$last_minute = null;
	scg_ar_long_prune($gwname);
	$last_rx_end = null;
	$stall_end = null;
	/* Zeit je Abschnitt seit dem letzten Empfang (ns), um Verarbeitungspausen zuzuordnen */
	$phase = array();
	$dn_cache = null;     /* letzte Ausgabe von dnctl sched/pipe show, gelesen um $dn_read */
	$dn_read = 0;
	$pt = function ($k, $t0) use (&$phase) {
		$phase[$k] = ($phase[$k] ?? 0) + (hrtime(true) - $t0);
	};
	$cfg_mtime = null;
	$cfg_err = false;
	/* Signal von Anwenden/Limiter-Neuanlage: alles sofort neu einlesen */
	clearstatcache(true, SCG_AR_RELOAD);
	$sig_mtime = @filemtime(SCG_AR_RELOAD);
	$sig_force = false;
	/* Latenz je Interface: Kanal (1..n) => array('tag', 'tos', 'next', 'i') */
	$latch = array();
	$latsig = null;
	$lat_act = array();   /* Modus "gateway": Kuerzel => zuletzt Verkehr durch die Queues dieses Gateways */
	$lat_qlast = null;
	$lat_mine = 0;        /* Probe-Kanaele mit Regel auf diesem Gateway */
	$next_qact = 0;
	$next_rotate = 0;
	$lat_iv = SCG_AR_LAT_MS / 1000;

	$gw_sleep_was = false;
	$gw_controlled = function () use ($ar) {
		$out = array();
		foreach ($ar->dirs as $x) {
			if (empty($x['hold'])) {
				$out[] = $x['pipe'];
			}
		}
		return $out;
	};
	/* Gateway-Prozess: Pruefungen alle 5 s (Status, Standardroute), Elternprozess je Sekunde */
	$gw_next = 0;
	$gw_parent_next = 0;
	$gw_exit = function ($why) use ($ar, $gw_controlled, $memf, $gwname) {
		syslog(LOG_NOTICE, "ShaperClassGen Autorate: gateway {$gwname} process ends ({$why}), its limiters are restored");
		scg_ar_restore_pipes($gw_controlled());
		@file_put_contents($memf, json_encode($ar->memory()));
		return 0;
	};
	if ($child) {
		/* Datenvolumen: nur Echo-Ziele, 1/s; keine Reflektoren */
		$cur_iv = $ar->gwcap ? max($interval, 1.0) : null;
		$what = (!$ar->control || !$gw_controlled()) ? 'measured only' : 'controlled';
		syslog(LOG_NOTICE, sprintf('ShaperClassGen Autorate: gateway %s %s (%s)%s', $gwname, $what,
			$bind !== null ? "pings from {$bind}" : 'no IPv4 address on ' . ($gw_real[$gwname] ?? '-') . ', no pings',
			$ar->gwcap ? ', data cap: echo targets only, 1/s' : ''));
	}

	while (true) {
		$now = microtime(true);
		if ($child) {
			if ($stop) {
				return $gw_exit('stopped');
			}
			/* Elternprozess weg (Dienst gestoppt): eigene Limiter zuruecksetzen und enden */
			if ($now >= $gw_parent_next) {
				$gw_parent_next = $now + (function_exists('posix_getppid') ? 1 : 5);
				if (!scg_ar_parent_alive($ppid)) {
					return $gw_exit('service stopped');
				}
			}
			/* Gateway-Status von pfSense, Standardroute ueber dieses Gateway (primaer: Latenz je Interface) */
			if ($now >= $gw_next) {
				$gw_next = $now + 5;
				$t0 = hrtime(true);
				$gst = scg_gw_status();
				$ar->gwonline = scg_ar_gw_online($ar->gwList, $gst);
				$pt('gwstatus', $t0);
				$t0 = hrtime(true);
				$defif = scg_ar_default_iface();
				$pt('route', $t0);
				$prim = scg_ar_gw_primary(array($gwname => $gw_entry), $sset, $defif, $gst) === $gwname;
				if ($prim !== $ar->primary) {
					$ar->primary = $prim;
					$latsig = null;
					$next_resolve = 0;
				}
			}
			/* Latenz je Interface ohne Standardroute: welche Interfaces nutzen dieses Gateway? (alle 10 s) */
			if ($lat_mine && !$ar->primary && !$ar->gwcap && $now >= $next_qact) {
				$next_qact = $now + 10;
				$t0 = hrtime(true);
				$nums = array();
				foreach ($ar->dirs as $x) {
					if ($x['num'] !== null) {
						$nums[] = (int)$x['num'];
					}
				}
				$o = array();
				exec('/sbin/dnctl queue show 2>/dev/null', $o);
				list(, $qnm) = scg_dn_names(true);
				if (scg_ar_lat_activity($lat_act, $lat_qlast, scg_ar_queue_tag_bytes($o, $qnm, $nums), $now)) {
					$next_resolve = 0;
				}
				$pt('queues', $t0);
			}
		}
		/*
		 * Failover-Erkennung: Laeuft die Standardroute (z. B. Gateway-Gruppe)
		 * ueber ein anderes physisches WAN als das gemessene, gilt die
		 * Ersatzleitung. VPN-Tunnel als Standardroute zaehlen nicht (laufen
		 * ueber das Haupt-WAN).
		 */
		/* Issue #52: Queues ohne CoDel reparieren (prueft selbst nur alle 30 s) */
		if (!$child && !empty($cfg['aqmfix']) && function_exists('scg_aqm_watch')) {
			scg_aqm_watch($aqm_st, $now);
		}
		if (!$child && $now >= $fo_next && $wan) {
			$fo_next = $now + 5;
			$def = scg_ar_default_iface();
			$target = ($def !== null && $def !== $wan[1] && !scg_if_is_tunnel($def)) ? $def : null;
			if ($target === $fo_cand) {
				$fo_count++;
			} else {
				$fo_cand = $target;
				$fo_count = 1;
			}
			$curIf = $ar->failover ? $ar->failover['if'] : null;
			if ($fo_count >= 2 && $target !== $curIf) {
				$descr = $target;
				foreach (get_configured_interface_with_descr() as $fif => $fd) {
					if (scg_if_real($fif) === $target) {
						$descr = $fd;
					}
				}
				$ar->setFailover($target, $descr, $now);
				if ($target !== null) {
					syslog(LOG_NOTICE, "ShaperClassGen Autorate: default route via {$descr} ({$target}), " .
						($ar->failover['profile'] === 'backup' ? 'backup values active' : 'control paused'));
					/* Volumen sparen: nur Echo-Ziele, einmal pro Sekunde; keine Reflektoren */
					if ($ts_on) {
						$set_ts(array());
					}
					$cur_iv = max($interval, 1.0);
				} else {
					syslog(LOG_NOTICE, 'ShaperClassGen Autorate: default route back on ' . $wan[2]);
					if ($ts_on && $ts_used) {
						$set_ts($ts_used);
					}
					$cur_iv = null;
				}
				$next_resolve = 0;
			}
		}
		$t_res = hrtime(true);
		if ($now >= $next_resolve) {
			/*
			 * Konfiguration nur neu einlesen, wenn config.xml sich geaendert hat
			 * (Geruest-Aenderungen verschieben die Limiter-Nummern). Das Einlesen
			 * einer grossen Konfiguration kann ueber eine Sekunde dauern.
			 */
			global $g;
			$cfile = (isset($g['conf_path']) ? $g['conf_path'] : '/cf/conf') . '/config.xml';
			clearstatcache(true, $cfile);
			$mt = @filemtime($cfile);
			$cfg_changed = $sig_force || ($mt !== false && $cfg_mtime !== null && $mt != $cfg_mtime);
			$sig_force = false;
			if ($cfg_changed) {
				if (scg_cfg_reload()) {
					$cfg_err = false;
				} else {
					/* Nicht eingelesen: beim naechsten Durchlauf erneut versuchen */
					if (!$cfg_err) {
						syslog(LOG_WARNING, 'ShaperClassGen Autorate: configuration could not be re-read');
					}
					$cfg_err = true;
					$mt = $cfg_mtime;
					$sig_force = true;
				}
			}
			if ($mt !== false && $mt !== null) {
				$cfg_mtime = $mt;
			}
			if ($cfg_changed && !$cfg_err) {
				$sset = scg_load_settings();
				if (scg_ar_gwmode($sset) !== $gwmode) {
					/* Modus gewechselt: Limiter zuruecksetzen, Dienst startet neu (daemon -r) */
					syslog(LOG_NOTICE, 'ShaperClassGen Autorate: shaping mode changed, restarting');
					scg_ar_restore_pipes($gwmode ? $gw_controlled() : array_column($ar->dirs, 'pipe'));
					@file_put_contents($memf, json_encode($ar->memory()));
					return 0;
				}
				/* Modus "gateway": geaenderte Paare/Profile startet der Elternprozess neu */
			}
			/*
			 * Limiter-Namen aus dem Zwischenspeicher (Issue #16). Gateway-Prozesse
			 * nehmen auch einen veralteten Stand und rechnen nie selbst (bis auf
			 * den allerersten Start); der Elternprozess rechnet nach Aenderungen neu.
			 */
			list($dn_pname) = scg_dn_names($child);
			$ar->resolve($dn_pname);
			$wan = scg_ar_wan($cfg);
			$ar->source = $wan ? array('kind' => 'iface', 'descr' => $wan[2], 'real' => $wan[1]) : array('kind' => 'limiter');
			if ($ar->failover) {
				$ar->source = array('kind' => 'iface', 'descr' => $ar->failover['descr'], 'real' => $ar->failover['if']);
			}
			if ($child) {
				/* Durchsatz: Summe der Interfaces aller Gateways des Paars */
				$ar->source = (($cfg['wanif'] ?? '') !== 'limiter' && $gw_real) ?
					array('kind' => 'iface', 'descr' => implode(' + ', $gw_descr), 'real' => implode(' + ', $gw_real), 'reals' => array_values($gw_real)) :
					array('kind' => 'limiter');
				/* Adresse des Gateway-Interfaces neu lesen (DHCP, PPPoE): Pings von der neuen Adresse */
				$na = scg_ar_if_ipv4($gw_real[$gwname] ?? '');
				if ($na !== $bind) {
					if ($na !== null && !$pinger->bindAddr($na)) {
						syslog(LOG_WARNING, "ShaperClassGen Autorate: gateway {$gwname}: pings cannot be sent from {$na} ({$pinger->err})");
						$na = null;
					}
					if ($na !== $bind) {
						syslog(LOG_NOTICE, "ShaperClassGen Autorate: gateway {$gwname}: " . ($na !== null ? "pings from {$na}" :
							'no IPv4 address on ' . ($gw_real[$gwname] ?? '-') . ', pings stop'));
					}
					$bind = $na;
					$ar->bindAddr = $na;
				}
			}
			/* Auswahldatei der Reflektoren: je Gateway im Modus "gateway" */
			$tsgw = $gwmode ? ($ar->gw['name'] ?? null) : null;
			$tsfile = scg_ts_sel_path($tsgw);
			/*
			 * Latenz je Interface: Kanaele aus den erzeugten Regeln. Bei jeder
			 * Konfigurationsaenderung und alle 5 min neue ICMP-IDs, damit ein
			 * State, der vor der Regel entstand (ohne Queue), nicht bestehen bleibt.
			 */
			/*
			 * Modus "gateway" (Issue #24): jeder Gateway-Prozess misst ueber seine
			 * eigenen Queues; der mit der Standardroute alle Interfaces, die anderen
			 * nur Interfaces mit Verkehr durch ihre Queues (scg_ar_lat_activity).
			 */
			$lat_all = scg_latprobe_channels();
			$cl = $child ? scg_ar_lat_channels_for($lat_all, $gwname, (bool)$ar->primary, $lat_act) : $lat_all;
			$lat_mine = $child ? count(scg_ar_lat_channels_for($lat_all, $gwname, true, array())) : 0;
			$sig = json_encode($cl);
			if ($sig !== $latsig || $cfg_changed || $now >= $next_rotate) {
				$latch = array();
				$tos = array();
				$ch = 1;
				foreach ($cl as $c) {
					$latch[$ch] = array('tag' => $c['tag'], 'tos' => $c['tos'], 'next' => $now + $lat_iv * $ch / (count($cl) + 1), 'i' => $ch);
					$tos[$ch] = $c['tos'];
					$ch++;
				}
				$pinger->channels($tos, $echo_ips, SCG_AR_LAT_MS);
				$ar->setLatChannels($cl);
				$latsig = $sig;
				$next_rotate = $now + SCG_AR_LAT_ROTATE;
			}
			/* Autorate-Pings: neue ICMP-IDs (neue pf-States) alle paar Minuten */
			if ($now >= $next_rot0) {
				if (method_exists($pinger, 'rotate0')) {
					$pinger->rotate0();
				}
				$next_rot0 = $now + SCG_AR_LAT_ROTATE;
			}
			/* Timestamp-Reflektoren: Auswahl uebernehmen, ausgefallene ersetzen, neu auswaehlen */
			if ($ts_on && $ts_manual && !$ar->gwcap) {
				if (!$ts_used) {
					$ts_used = $ts_manual;
					$set_ts($ts_used);
					$ar->tsInfo = array('src' => 'manual');
				}
			} elseif ($ts_on && $ar->failover === null && !$ar->gwcap) {
				/* Datenvolumen (Modus "gateway"): keine Reflektoren, keine Auswahl */
				clearstatcache(true, $tsfile);
				$smt = @filemtime($tsfile);
				if ($smt !== false && $smt !== $ts_sel_mtime) {
					$ts_sel_mtime = $smt;
					$sel = scg_ts_selection($tsgw);
					if ($sel && !empty($sel['chosen'])) {
						$ex = scg_ts_excluded($sel);
						$ts_used = array_values(array_diff(array_column($sel['chosen'], 'ip'), $ex));
						$ts_spare = array_values(array_diff(array_column($sel['spare'] ?? array(), 'ip'), $ex));
						$set_ts($ts_used);
					}
					$ar->tsInfo = array('src' => 'auto', 'country' => $sel['country'] ?? '', 'list' => $sel['src'] ?? '',
						't' => $sel['t'] ?? null, 'err' => $sel['err'] ?? '');
				}
				/*
				 * Reflektoren nur bewerten, wenn die Leitung selbst antwortet: nicht
				 * waehrend und kurz nach einer Pause (Speedtest), nicht in der ersten
				 * Minute nach dem Start, und "tot" nur, wenn die Echo-Ziele in
				 * derselben Zeit geantwortet haben. Sonst ist es die Leitung.
				 */
				$health = !$ar->paused && $now >= $ts_health_after && !($child && in_array($ar->gwstate, array('down', 'sleeping'), true));
				$echo_ok = false;
				foreach ($echo_ips as $eip) {
					if (isset($ar->refl[$eip]) && $ar->refl[$eip]['last'] >= $now - 5) {
						$echo_ok = true;
					}
				}
				$dead = array();
				if ($health && $echo_ok) {
					foreach ($ar->deadTs($now) as $ip) {
						$dead[] = $ip;
						syslog(LOG_NOTICE, sprintf('ShaperClassGen Autorate: reflector %s replaced (no answer for 30 s, echo targets answer)', $ip));
					}
				}
				/*
				 * Reflektoren mit viel Verlust (manche begrenzen Timestamp-Antworten)
				 * ersetzen – aber nur, wenn sie deutlich mehr verlieren als die
				 * anderen Ziele im selben Zeitraum. Bei Stau verlieren alle; dann
				 * wird nichts ersetzt (scg_ar_lossy).
				 */
				$win = array();
				foreach (array_unique(array_merge($ts_used, $echo_ips)) as $ip) {
					$c = $pinger->count[$ip][0] ?? null;
					if ($c === null) {
						continue;
					}
					$prev = $ts_lossnap[$ip] ?? array(0, 0);
					$win[$ip] = array($c[0] - $prev[0], $c[1] - $prev[1]);
					$ts_lossnap[$ip] = array($c[0], $c[1]);
				}
				foreach ($health ? scg_ar_lossy($win, $ts_used) : array() as $ip => $info) {
					if (!in_array($ip, $dead, true)) {
						$dead[] = $ip;
						syslog(LOG_NOTICE, sprintf('ShaperClassGen Autorate: reflector %s replaced (%.0f %% loss, other targets %.0f %%)', $ip, $info[0], $info[1]));
					}
				}
				/* Grundlatenz weit ueber den anderen: Reflektor ist langsam oder ueberlastet */
				$bases = array();
				foreach ($ts_used as $ip) {
					if (isset($ar->refl[$ip]) && $ar->refl[$ip]['baseline'] !== null && $ar->refl[$ip]['last'] >= $now - 10) {
						$bases[$ip] = $ar->refl[$ip]['baseline'];
					}
				}
				foreach ($health ? scg_ar_base_outliers($bases) : array() as $ip => $info) {
					if (!in_array($ip, $dead, true)) {
						$dead[] = $ip;
						syslog(LOG_NOTICE, sprintf('ShaperClassGen Autorate: reflector %s replaced (base latency %.0f ms, others %.0f ms)', $ip, $info[0], $info[1]));
					}
				}
				if ($dead) {
					foreach ($dead as $ip) {
						$rep = null;
						while ($ts_spare && ($rep === null || in_array($rep, $ts_used, true))) {
							$rep = array_shift($ts_spare);
						}
						$k = array_search($ip, $ts_used, true);
						if ($k !== false) {
							if ($rep !== null && !in_array($rep, $ts_used, true)) {
								$ts_used[$k] = $rep;
							} else {
								unset($ts_used[$k]);
							}
						}
					}
					$ts_used = array_values($ts_used);
					$set_ts($ts_used);
					/* Merken: auch nach Neustart und bei der naechsten Auswahl nicht wieder nehmen */
					scg_ts_selection_store($ts_used, $ts_spare, $dead, $tsgw);
					clearstatcache(true, $tsfile);
					$ts_sel_mtime = @filemtime($tsfile);
				}
				$need = ($smt === false || $smt < time() - SCG_AR_TS_SEL_AGE || count($ts_used) < 2);
				/* Auswahl ueber ein anderes WAN getroffen (z. B. waehrend eines Failovers): neu auswaehlen */
				$selw = (scg_ts_selection($tsgw) ?: array())['wan'] ?? null;
				$mwan = $gwmode ? ($ar->gw['real'] ?? null) : ($wan ? $wan[1] : null);
				if ($mwan && $selw !== null && $selw !== '' && $selw !== $mwan && !($gwmode && scg_if_is_tunnel($selw))) {
					$need = true;
				}
				/* Modus "gateway": Auswahl ueber dieses Gateway, nicht solange es down ist (eine Auswahl gleichzeitig) */
				/* Unter Stau nicht auswaehlen (Kandidaten saehen langsam aus); in einer Minute erneut pruefen */
				if ($need && $now >= $ts_next_spawn && $ar->congested($now)) {
					if (!$ts_wait_logged) {
						syslog(LOG_NOTICE, 'ShaperClassGen Autorate: reflector selection' . ($tsgw !== null ? " for {$tsgw}" : '') . ' postponed, the line is congested');
						$ts_wait_logged = true;
					}
					$ts_next_spawn = $now + 60;
				}
				if ($need && $now >= $ts_next_spawn && !($child && ($bind === null || $ar->gwstate === 'down'))) {
					$ts_wait_logged = false;
					$busy = scg_ts_select_running($tsgw);
					scg_ts_spawn_select($tsgw);
					$ts_next_spawn = $now + ($busy ? 60 : 600);
				}
			}
			$next_resolve = $now + 30;
		}
		/*
		 * Schutz vor Messfehlern: Die RTT wird beim Verarbeiten der Antwort
		 * gemessen. War der Dienst seit dem letzten Empfang laenger als 20 ms
		 * mit anderem beschaeftigt (dnctl, Konfiguration lesen ...), koennen
		 * Antworten im Socket gewartet haben. Betroffen sind nur Pings, die
		 * vor dem Ende dieser Pause gesendet wurden; die werden verworfen.
		 */
		$pt('resolve', $t_res);
		$busy_end = hrtime(true);
		if ($last_rx_end !== null && $busy_end - $last_rx_end > 20e6) {
			$stall_end = $busy_end;
			/* Zuordnung: groesster gemessener Abschnitt; deckt er weniger als die Haelfte, war der Prozess nicht dran (CPU/VM) */
			$gap = $busy_end - $last_rx_end;
			arsort($phase);
			$why = key($phase);
			if ($why === null || current($phase) < $gap / 2) {
				$why = 'other';
			}
			$gms = round($gap / 1e6, 1);
			$ar->stalls['n']++;
			$ar->stalls['max'] = max($ar->stalls['max'], $gms);
			$ar->stalls['why'][$why] = ($ar->stalls['why'][$why] ?? 0) + 1;
			$ar->stalls['maxby'][$why] = max($ar->stalls['maxby'][$why] ?? 0, $gms);
			/* Lange Pausen (> 1 s): Regelung stand still, im Systemlog festhalten */
			if ($gap > 1e9) {
				$parts = array();
				foreach ($phase as $k => $v) {
					if ($v >= 1e6) {
						$parts[] = $k . ' ' . round($v / 1e6) . ' ms';
					}
				}
				syslog(LOG_NOTICE, sprintf('ShaperClassGen Autorate: %sprocessing pause of %.1f s (%s)',
					$child ? "gateway {$gwname}: " : '', $gap / 1e9, $parts ? implode(', ', $parts) : 'no measured section, process got no CPU time'));
			}
		}
		/*
		 * Datenvolumen, Leitung im Leerlauf: keine Pings (Durchsatz kommt von den
		 * Interface-Zaehlern). Gateway ohne Adresse: keine Pings; Gateway down:
		 * nur Echo-Ziele, 1/s.
		 */
		$gw_down = $child && ($bind === null || $ar->gwstate === 'down');
		$no_ping = $ar->sleeping || ($child && $bind === null);
		foreach ($no_ping ? array() : $next_ping as $ip => $t) {
			if ($now >= $t) {
				if ($gw_down && !in_array($ip, $echo_ips, true)) {
					$next_ping[$ip] = max($t + 1.0, $now);
					continue;
				}
				if ($ts_on && !empty($ar->refl[$ip]['ts'])) {
					$pinger->sendTs($ip);
				} else {
					$pinger->send($ip);
				}
				$next_ping[$ip] = max($t + ($gw_down ? max($cur_iv ?? $interval, 1.0) : ($cur_iv ?? $interval)), $now);
			}
		}
		/* Latenz je Interface; waehrend eines Speedtests nicht (Limiter evtl. gedrosselt) */
		$lat_wake = $next_tick;
		/* Latenz-Proben pausieren auch im Failover (Volumen der Ersatzleitung) */
		if (!$ar->paused && $ar->failover === null && !$ar->gwcap && !$gw_down) {
			foreach ($latch as $ch => &$c) {
				if ($now >= $c['next']) {
					$pinger->send($echo_ips[$c['i']++ % count($echo_ips)], $ch, $c['tos']);
					$c['next'] = max($c['next'] + $lat_iv, $now);
				}
				$lat_wake = min($lat_wake, $c['next']);
			}
			unset($c);
		}
		$wake = ($no_ping || !$next_ping) ? min($next_tick, $lat_wake) : min(min($next_ping), $next_tick, $lat_wake);
		$wait = max(0, (int)(($wake - microtime(true)) * 1e6));
		foreach ($pinger->receive($wait) as $res) {
			if ($res[2] !== null && $stall_end !== null && $res[2] < $stall_end) {
				$ar->discarded++;
				continue;
			}
			$ch = $res[3] ?? 0;
			if ($ch == 0) {
				$ar->onRtt($res[0], $res[1], microtime(true), $res[4] ?? null);
			} elseif (isset($latch[$ch])) {
				$ar->onLatRtt($latch[$ch]['tag'], $res[1], microtime(true));
			}
		}
		$last_rx_end = hrtime(true);
		$phase = array();
		foreach ($pinger->expire(SCG_AR_TIMEOUT_MS) as $l) {
			if ($l[1] == 0) {
				$ar->onLost($l[0], microtime(true));
			} elseif (isset($latch[$l[1]])) {
				$ar->onLatLost($latch[$l[1]]['tag'], microtime(true));
			}
		}
		$now = microtime(true);
		$t_tick = hrtime(true);
		if ($now >= $next_tick) {
			clearstatcache(true, SCG_AR_RELOAD);
			$smt = @filemtime(SCG_AR_RELOAD);
			if ($smt !== false && $smt !== $sig_mtime) {
				$sig_mtime = $smt;
				$sig_force = true;
				$next_resolve = 0;
			}
			/* Speedtest-Pause: Datei mit Ablaufzeit, verwaiste Dateien laufen von selbst ab */
			clearstatcache(true, SCG_AR_PAUSE);
			$pz = file_exists(SCG_AR_PAUSE) ? intval(@file_get_contents(SCG_AR_PAUSE)) : 0;
			$ar->paused = ($pz > time());
			if ($ar->paused) {
				/* nach dem Speedtest 10 s Ruhe, bevor Reflektoren wieder bewertet werden */
				$ts_health_after = $now + 10;
			}
			/* Sicherheitsnetz: gedrosselte Limiter eines abgebrochenen exklusiven Tests zuruecksetzen */
			if (!$ar->paused && file_exists(SCG_ST_SQUEEZE)) {
				$sq = json_decode((string)@file_get_contents(SCG_ST_SQUEEZE), true);
				if (!is_array($sq) || ($sq['until'] ?? 0) < time()) {
					scg_st_unsqueeze();
				}
			}
			/*
			 * Limiter auslesen (Issue #16): dnctl wartet unter Last oft auf den
			 * Kernel. Kommt der Durchsatz von den Interface-Zaehlern, werden die
			 * Limiter nur noch alle 2 s gelesen (Bandbreite: zurueckgesetzt?);
			 * dazwischen gelten die zuletzt gelesenen Werte plus eigene Aenderungen.
			 */
			$t0 = hrtime(true);
			$dn_every = (($ar->source['kind'] ?? '') === 'iface') ? 2.0 : 0.0;
			if ($dn_cache === null || $now - $dn_read >= $dn_every - 0.05) {
				$out = array();
				exec('/sbin/dnctl sched show 2>/dev/null', $out);
				$sched = scg_dn_parse_pipes($out);
				$out = array();
				exec('/sbin/dnctl pipe show 2>/dev/null', $out);
				$pipe = scg_dn_parse_pipes($out);
				$dn_cache = array($sched, $pipe);
				$dn_read = $now;
			} else {
				list($sched, $pipe) = $dn_cache;
			}
			$pt('dnctl', $t0);
			$t_tick += hrtime(true) - $t0;
			$pipes = array();
			foreach ($ar->dirs as $x) {
				$n = $x['num'];
				if ($n === null) {
					continue;
				}
				$s = $sched[$n] ?? null;
				$p = $pipe[$n] ?? null;
				$src = ($s && $s['lines'] > 0) ? $s : $p;
				if ($src) {
					$pipes[$n] = array('bw' => ($s['bw'] ?? $p['bw'] ?? 0), 'bytes' => $src['bytes']);
				}
			}
			$ifbytes = null;
			$mif = $ar->failover ? $ar->failover['if'] : ($wan ? $wan[1] : null);
			if ($child) {
				/* Summe ueber die Interfaces aller Gateways des Paars */
				$mif = null;
				if (($ar->source['kind'] ?? '') === 'iface') {
					$sum = null;
					foreach ($ar->source['reals'] as $r) {
						$st = scg_if_bytes($r);
						if ($st !== null) {
							$sum = array('down' => ($sum['down'] ?? 0.0) + $st['in'], 'up' => ($sum['up'] ?? 0.0) + $st['out']);
						}
					}
					$ifbytes = $sum;
				}
			}
			if ($mif !== null) {
				$st = scg_if_bytes($mif);
				if ($st !== null) {
					$ifbytes = array('down' => $st['in'], 'up' => $st['out']);
				}
			}
			/* Gateway down und ohne Verkehr: Limits auf der Basis */
			$ar->holdBase = $child && $ar->gwstate === 'down';
			$t0 = hrtime(true);
			$wasBlind = $ar->blind;
			$bwset = $ar->tick($now, $pipes, $ifbytes);
			if ($ar->blind !== $wasBlind) {
				syslog(LOG_WARNING, 'ShaperClassGen Autorate' . ($gwname !== null ? " ({$gwname})" : '') . ': ' .
					($ar->blind ? 'no answers from any ping target for ' . SCG_AR_BLIND . ' s, limits go to the idle value and are not raised until answers return'
						: 'ping targets answer again, control resumed'));
			}
			foreach ($bwset as $num => $kbit) {
				if (scg_ar_set_bw($num, $kbit) && $dn_cache !== null) {
					/* zwischengespeicherte Werte nachfuehren, sonst saehe die naechste Runde einen "Reset" */
					foreach (array(0, 1) as $ci) {
						if (isset($dn_cache[$ci][$num])) {
							$dn_cache[$ci][$num]['bw'] = max(1, (int)round($kbit)) * 1000;
						}
					}
				}
			}
			$pt('setbw', $t0);
			$t_tick += hrtime(true) - $t0;
			$ar->recordRates($now);
			if ($ar->sleeping !== $gw_sleep_was) {
				$gw_sleep_was = $ar->sleeping;
				syslog(LOG_NOTICE, 'ShaperClassGen Autorate: ' . ($child ? "gateway {$gwname}: " : '') .
					($ar->sleeping ? 'line idle, pings sleep (data cap)' : 'traffic on the line, pings resume'));
			}
			if ($child) {
				$gst = scg_ar_gw_state($ar->paused, $bind, $ar->gwonline ?? true, $ar->lineIdle(), $ar->sleeping);
				if ($gst !== $ar->gwstate) {
					if ($gst === 'down') {
						syslog(LOG_NOTICE, "ShaperClassGen Autorate: gateway {$gwname} down and without traffic, limits at base");
					} elseif ($ar->gwstate === 'down') {
						syslog(LOG_NOTICE, "ShaperClassGen Autorate: gateway {$gwname} " . ($ar->gwonline ? 'online again' : 'carries traffic') . ", controlled");
						$ar->clearBloat();
					}
					$ar->gwstate = $gst;
				}
			}
			$next_tick += $tick;
			if ($next_tick < $now) {
				$next_tick = $now + $tick;
			}
		}
		$pt('tick', $t_tick);
		$t0 = hrtime(true);
		/* Langzeitverlauf: jede volle Minute anhaengen, stuendlich auf 48 h kuerzen */
		$minute = (int)(floor($now / 60) * 60);
		if ($last_minute === null) {
			$last_minute = $minute;
		} elseif ($minute > $last_minute) {
			$rec = $ar->minuteRecord($last_minute);
			if ($rec) {
				@file_put_contents($longf, json_encode($rec) . "\n", FILE_APPEND | LOCK_EX);
			}
			$last_minute = $minute;
			if ($minute % 3600 == 0) {
				scg_ar_long_prune($gwname);
			}
		}
		if ($now >= $next_baseline) {
			@file_put_contents($memf, json_encode($ar->memory()));
			$next_baseline = $now + 60;
		}
		$pt('files', $t0);
		$t0 = hrtime(true);
		if ($now >= $next_status) {
			$ar->late = isset($pinger->late) ? $pinger->late : array(0, 0);
			$ar->pcount = isset($pinger->count) ? $pinger->count : array();
			$ar->sendErr = isset($pinger->sendErr) ? $pinger->sendErr : array();
			$st = $ar->status($pinger->mode, $pinger->err);
			if ($child) {
				$st['ppid'] = (int)$ppid;
			}
			@file_put_contents($statf . '.tmp', json_encode($st));
			@rename($statf . '.tmp', $statf);
			$next_status = $now + 1;
		}
		$pt('status', $t0);
	}
}

/* ------------------------------------------------------------------ */
/* Modus "gateway": Elternprozess (ein Kindprozess je Gateway)         */
/* ------------------------------------------------------------------ */

/*
 * Startet je scg_ar_gw_children() einen Prozess "shaperclassgen_autorate.php
 * gw <Gateway> <eigene PID>", startet beendete nach 5 s neu, gleicht die
 * Prozesse bei Konfigurationsaenderungen ab, zieht alle 5 s die Regeln
 * gefolgter VPN-Gateways nach und schreibt jede Sekunde den Hauptstatus
 * (scg_ar_multi_status). Beim Beenden (SIGTERM, mit pcntl): Kinder beenden,
 * alle Limiter-Paare zuruecksetzen. Ohne pcntl beenden sich die Kinder selbst,
 * sobald der Elternprozess fehlt, und setzen ihre Limiter zurueck.
 */
function scg_ar_run_parent($cfg) {
	$me = getmypid();
	$stop = false;
	if (function_exists('pcntl_async_signals') && function_exists('pcntl_signal')) {
		pcntl_async_signals(true);
		foreach (array(SIGTERM, SIGINT, SIGHUP) as $sig) {
			pcntl_signal($sig, function () use (&$stop) {
				$stop = true;
			});
		}
	}
	/* Gateway-Prozesse eines frueheren Laufs (Absturz, Neustart durch daemon) beenden */
	foreach (scg_ar_gw_status_files() as $f) {
		$j = json_decode((string)@file_get_contents($f), true);
		$pid = (int)($j['pid'] ?? 0);
		if (is_array($j) && isset($j['ppid']) && (int)$j['ppid'] !== $me && $pid > 1 && $pid !== $me &&
		    @filemtime($f) > time() - 30 && scg_ar_pid_alive($pid)) {
			syslog(LOG_NOTICE, "ShaperClassGen Autorate: stopping gateway process {$pid} of an earlier run");
			scg_ar_kill($pid);
		}
	}
	/* Alle Paare auf ihre konfigurierte Bandbreite; die Kinder setzen dann ihre Werte */
	scg_ar_restore();
	syslog(LOG_NOTICE, 'ShaperClassGen Autorate started: queues per gateway, one process per gateway');

	$sset = scg_load_settings();
	$kids = array();      /* Gateway => array('proc', 'sig', 'entry', 'dead' => Zeitpunkt oder null) */
	$plan = array();
	$primary = null;
	$next5 = 0;
	$next_status = 0;
	$cfg_mtime = null;
	$cfg_err = false;
	clearstatcache(true, SCG_AR_RELOAD);
	$sig_mtime = @filemtime(SCG_AR_RELOAD);
	$sig_force = false;
	$restart_mode = false;
	$aqm_st = array();

	$start = function ($gw, $e, $sig) use (&$kids, $me) {
		$cmd = array('/usr/local/bin/php', '-f', '/usr/local/pkg/shaperclassgen_autorate.php', 'gw', (string)$gw, (string)$me);
		$p = @proc_open($cmd, array(0 => array('file', '/dev/null', 'r'), 1 => array('file', '/dev/null', 'w'),
			2 => array('file', '/dev/null', 'w')), $pipes);
		$kids[$gw] = array('proc' => is_resource($p) ? $p : null, 'sig' => $sig, 'entry' => $e, 'dead' => is_resource($p) ? null : microtime(true));
		if (!is_resource($p)) {
			syslog(LOG_WARNING, "ShaperClassGen Autorate: process for gateway {$gw} could not be started");
		}
	};
	/* Kinder beenden (alle gleichzeitig, hoechstens 3 s warten) und ihre Limiter zuruecksetzen */
	$stopk = function ($names) use (&$kids) {
		$pipes = array();
		foreach ($names as $gw) {
			if (!empty($kids[$gw]['proc'])) {
				@proc_terminate($kids[$gw]['proc'], 15);
			}
		}
		$end = microtime(true) + 3;
		foreach ($names as $gw) {
			$p = $kids[$gw]['proc'] ?? null;
			while ($p && microtime(true) < $end && (proc_get_status($p)['running'] ?? false)) {
				usleep(50000);
			}
			if ($p) {
				if (proc_get_status($p)['running'] ?? false) {
					@proc_terminate($p, 9);
				}
				@proc_close($p);
			}
			$prof = $kids[$gw]['entry']['prof'] ?? null;
			foreach (array('down', 'up') as $d) {
				if (!empty($prof['pipes'][$d])) {
					$pipes[] = $prof['pipes'][$d];
				}
			}
			unset($kids[$gw]);
		}
		scg_ar_restore_pipes(array_values(array_unique($pipes)));
	};

	while (!$stop) {
		$now = microtime(true);
		if ($now >= $next5) {
			$next5 = $now + 5;
			/* VPN-Regeln einer gefolgten Gruppe nachziehen */
			if (function_exists('scg_gw_follow_refresh')) {
				$chg = scg_gw_follow_refresh();
				if ($chg) {
					syslog(LOG_NOTICE, 'ShaperClassGen Autorate: rules of following VPN gateways updated: ' . implode(', ', (array)$chg));
				}
			}
			/* Issue #52: Queues ohne CoDel reparieren (prueft selbst nur alle 30 s) */
			if (!empty($cfg['aqmfix']) && function_exists('scg_aqm_watch')) {
				scg_aqm_watch($aqm_st, $now);
			}
			/* Konfiguration neu einlesen, wenn config.xml sich geaendert hat oder Anwenden signalisiert */
			global $g;
			$cfile = (isset($g['conf_path']) ? $g['conf_path'] : '/cf/conf') . '/config.xml';
			clearstatcache(true, $cfile);
			clearstatcache(true, SCG_AR_RELOAD);
			$smt = @filemtime(SCG_AR_RELOAD);
			if ($smt !== false && $smt !== $sig_mtime) {
				$sig_mtime = $smt;
				$sig_force = true;
			}
			$mt = @filemtime($cfile);
			$changed = $sig_force || ($mt !== false && $cfg_mtime !== null && $mt != $cfg_mtime);
			$sig_force = false;
			if ($changed) {
				if (scg_cfg_reload()) {
					$cfg_err = false;
					$sset = scg_load_settings();
					$cfg = scg_ar_settings();
				} else {
					if (!$cfg_err) {
						syslog(LOG_WARNING, 'ShaperClassGen Autorate: configuration could not be re-read');
					}
					$cfg_err = true;
					$mt = $cfg_mtime;
					$sig_force = true;
				}
			}
			if ($mt !== false && $mt !== null) {
				$cfg_mtime = $mt;
			}
			/* Limiter-Namen fuer die Gateway-Prozesse aktuell halten (rechnet nur nach Aenderungen, Issue #16) */
			if (!$cfg_err) {
				scg_dn_names();
			}
			if (!scg_ar_gwmode($sset) || (empty($cfg['enable']) && empty($cfg['monitor']))) {
				/* Modus gewechselt oder Autorate aus: alles zuruecksetzen, daemon startet neu */
				syslog(LOG_NOTICE, 'ShaperClassGen Autorate: shaping mode or settings changed, restarting');
				$restart_mode = true;
				break;
			}
			$gst = scg_gw_status();
			$def = scg_ar_default_iface();
			$want = scg_ar_gw_children($cfg, $sset, scg_ar_gw_active($sset, $def, $gst));
			$sigs = array();
			foreach ($want as $gw => $e) {
				$sigs[$gw] = md5(json_encode(array($e, $cfg)));
			}
			$gone = array();
			foreach ($kids as $gw => $k) {
				if (!isset($want[$gw]) || $k['sig'] !== $sigs[$gw]) {
					$gone[] = $gw;
				}
			}
			if ($gone) {
				syslog(LOG_NOTICE, 'ShaperClassGen Autorate: gateway processes stopped (configuration changed): ' . implode(', ', $gone));
				$stopk($gone);
			}
			foreach ($want as $gw => $e) {
				if (!isset($kids[$gw])) {
					$start($gw, $e, $sigs[$gw]);
				}
			}
			$plan = $want;
			$primary = scg_ar_gw_primary($want, $sset, $def, $gst);
		}
		/* Beendete Kinder nach 5 s neu starten */
		foreach (array_keys($kids) as $gw) {
			$k = $kids[$gw];
			if ($k['proc'] !== null) {
				$ps = proc_get_status($k['proc']);
				if (!($ps['running'] ?? false)) {
					@proc_close($k['proc']);
					$kids[$gw]['proc'] = null;
					$kids[$gw]['dead'] = $now;
					syslog(LOG_WARNING, sprintf('ShaperClassGen Autorate: process for gateway %s ended (exit code %d), restart in 5 s', $gw, $ps['exitcode'] ?? -1));
				}
			} elseif ($now >= ($k['dead'] ?? 0) + 5) {
				$start($gw, $k['entry'], $k['sig']);
			}
		}
		if ($now >= $next_status) {
			$stats = array();
			foreach (array_keys($plan) as $gw) {
				$stats[$gw] = isset($kids[$gw]) ? scg_ar_status($gw) : null;
			}
			$main = scg_ar_multi_status($stats, $primary, $me);
			@file_put_contents(SCG_AR_STATUS . '.tmp', json_encode($main));
			@rename(SCG_AR_STATUS . '.tmp', SCG_AR_STATUS);
			$next_status = $now + 1;
		}
		usleep(250000);
	}
	$stopk(array_keys($kids));
	scg_ar_restore();
	if (!$restart_mode) {
		syslog(LOG_NOTICE, 'ShaperClassGen Autorate stopped, limiters restored');
	}
	return 0;
}
