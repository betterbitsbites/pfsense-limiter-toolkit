<?php
/*
 * firewall_shaper_autorate.php
 *
 * Settings for the Autorate service of the Shaper Class Generator.
 * Licensed under the Apache License, Version 2.0
 */

##|+PRIV
##|*IDENT=page-firewall-shaperautorate
##|*NAME=Firewall: Traffic Shaper: Autorate
##|*DESCR=Allow access to the 'Firewall: Traffic Shaper: Autorate' page.
##|*MATCH=firewall_shaper_autorate.php*
##|-PRIV

require_once("guiconfig.inc");
/* Waehrend eines Paket-Updates fehlen die Bibliotheken kurz: ruhig abbrechen statt PHP-Absturzbericht */
foreach (array('shaperclassgen.inc', 'shaperclassgen_i18n.inc', 'shaperclassgen_autorate.inc', 'shaperclassgen_speedtest.inc') as $scg_f) {
	if (!is_readable("/usr/local/pkg/{$scg_f}")) {
		http_response_code(503);
		header('Retry-After: 10');
		echo 'ShaperClassGen is being updated, please reload in a few seconds.';
		exit;
	}
}
require_once("/usr/local/pkg/shaperclassgen_autorate.inc");

$pgtitle = array(gettext("Firewall"), gettext("Traffic Shaper"), "Autorate");
$pglinks = array("", "firewall_shaper.php", "@self");
$shortcut_section = "trafficshaper-limiters";

function h($v) {
	return htmlspecialchars((string)$v, ENT_QUOTES, 'UTF-8');
}

$pipes = scg_pipes();
$a = scg_ar_settings();
/* Modus "Queues pro Gateway" (0.7.0): Autorate-Profil je Gateway statt fester Limiter und Ersatzwerte */
$sset = scg_load_settings();
$gwmode = scg_ar_gwmode($sset);
$gwprof = $gwmode ? scg_ar_gw_profiles($a, $sset) : array();
$input_errors = array();
$msgs = array();

/* Abfrage der Seite, solange eine Reflektor-Auswahl laeuft: fertig -> Seite neu laden */
if (isset($_GET['tsbusy'])) {
	$busy = false;
	if ($gwmode) {
		foreach ($gwprof as $gwn => $gp) {
			if (empty($gp['cap']) && scg_ts_select_running($gwn)) {
				$busy = true;
			}
		}
	} else {
		$busy = scg_ts_select_running();
	}
	header('Content-Type: application/json');
	echo json_encode(array('busy' => $busy));
	exit;
}

if ($_POST) {
	$act = $_POST['act'] ?? 'save';
	/*
	 * Nach erfolgreicher Aktion umleiten (Post/Redirect/Get): Neu laden der
	 * Seite schickt das Formular sonst erneut und speichert/startet nochmals.
	 */
	$done = null;
	if ($act == 'restart') {
		scg_ar_service('restart');
		$done = 'restarted';
	} elseif ($act == 'tsselect') {
		if ($gwmode) {
			/* Auswahl je Gateway (Issue #22): nur Gateways mit eigenem Paar und ohne Datenvolumen */
			$tsgw = (string)($_POST['ts_select_gw'] ?? '');
			if (isset($gwprof[$tsgw]) && empty($gwprof[$tsgw]['cap'])) {
				scg_ts_spawn_select($tsgw);
				$done = 'tsselect';
			}
		} else {
			scg_ts_spawn_select();
			$done = 'tsselect';
		}
	} else {
		$a['enable'] = !empty($_POST['enable']);
		$im = (string)($_POST['idlemode'] ?? 'learned');
		$a['idlemode'] = in_array($im, array('learned', 'base', 'limiter'), true) ? $im : 'learned';
		$a['learnbase'] = ($a['idlemode'] === 'learned');
		$a['monitor'] = !empty($_POST['monitor']);
		$a['aqmfix'] = !empty($_POST['aqmfix']);
		if (!$gwmode) {
			foreach (array('down', 'up') as $d) {
				foreach (array('pipe', 'min', 'base', 'max') as $k) {
					$a[$d][$k] = trim(str_replace(',', '.', $_POST["{$d}_{$k}"] ?? ''));
				}
			}
		} else {
			/* Profile je Gateway; Limiter und Ersatzwerte des Einzel-Modus bleiben unveraendert gespeichert */
			foreach ((array)($_POST['gwp'] ?? array()) as $row) {
				$name = is_array($row) ? (string)($row['name'] ?? '') : '';
				if (!isset($gwprof[$name])) {
					continue;
				}
				$e = array('enable' => !empty($row['enable']));
				foreach (array('down', 'up') as $d) {
					foreach (array('min', 'base') as $k) {
						$e[$d][$k] = trim(str_replace(',', '.', (string)($row["{$d}_{$k}"] ?? '')));
					}
					/* Maximum = Bandbreite des Limiters; nur mitspeichern, wenn Minimum/Basis eingetragen sind */
					$e[$d]['max'] = ($e[$d]['min'] !== '' || $e[$d]['base'] !== '') ? $gwprof[$name][$d]['max'] : '';
				}
				$a['gw'][$name] = scg_ar_gw_norm($e);
			}
		}
		$a['reflectors'] = trim($_POST['reflectors'] ?? '');
		$a['pingmode'] = ($_POST['pingmode'] ?? 'echo') === 'ts' ? 'ts' : 'echo';
		$a['ts_country'] = strtoupper(trim($_POST['ts_country'] ?? ''));
		$a['ts_manual'] = implode(' ', scg_ar_iplist($_POST['ts_manual'] ?? ''));
		if (!$gwmode) {
			$a['wanif'] = trim($_POST['wanif'] ?? '');
			foreach (array('down', 'up') as $d) {
				foreach (array('min', 'base', 'max') as $k) {
					$a['bk'][$d][$k] = trim(str_replace(',', '.', $_POST["bk_{$d}_{$k}"] ?? ''));
				}
			}
		} elseif (($_POST['gwwanif'] ?? '') === 'limiter') {
			$a['wanif'] = 'limiter';
		} elseif ($a['wanif'] === 'limiter') {
			$a['wanif'] = '';
		}
		foreach (array('interval', 'threshold', 'decfactor', 'incstep', 'tick') as $k) {
			$a[$k] = trim(str_replace(',', '.', $_POST[$k] ?? ''));
		}
		scg_ar_validate($a, $input_errors, $sset);
		if (!$input_errors) {
			foreach (array('interval', 'tick') as $k) {
				$a[$k] = intval($a[$k]);
			}
			foreach (array('threshold', 'decfactor', 'incstep') as $k) {
				$a[$k] = floatval($a[$k]);
			}
			$s = scg_load_settings();
			$s['autorate'] = $a;
			scg_store_settings($s);
			write_config("ShaperClassGen: Autorate settings saved");
			scg_ar_service('restart');
			$done = $a['enable'] ? 'saved' : ($a['monitor'] ? 'saved_monitor' : 'saved_off');
		}
	}
	if ($done !== null) {
		header('Location: firewall_shaper_autorate.php?done=' . $done);
		exit;
	}
}
$done_msgs = array(
	'restarted' => scg_t('Service restarted.'),
	'tsselect' => scg_t('Reflector selection started. It takes about 30 s, the first time up to a minute longer (list download); then reload this page.'),
	'saved' => scg_t('Saved, service restarted.'),
	'saved_monitor' => scg_t('Saved. Limiter bandwidths restored; the service only measures latency.'),
	'saved_off' => scg_t('Saved, service stopped and limiter bandwidths restored.'),
);
if (!$_POST && isset($done_msgs[$_GET['done'] ?? ''])) {
	$msgs[] = $done_msgs[$_GET['done']];
}

$running = scg_ar_running();
$status = scg_ar_status();
/* Aktives Gateway: vom laufenden Dienst, sonst aus der Standardroute */
$gwactive = null;
if ($gwmode) {
	$gwactive = !empty($status['gwmode']) ? ($status['gwactive'] ?? null) : scg_ar_gw_active($sset, scg_ar_default_iface());
	/* nach einem Eingabefehler die eingegebenen Werte zeigen */
	foreach ($gwprof as $gwn => $gp) {
		if (isset($a['gw'][$gwn])) {
			$gwprof[$gwn] = array_merge($gp, scg_ar_gw_norm($a['gw'][$gwn]));
		}
	}
}
/*
 * Mehrere aktive Gateways (Issue #22): der Dienst schreibt 'multi' und je
 * Gateway-Prozess seinen Status unter 'gws'. Ohne 'multi' (alter Dienst)
 * bleibt die Anzeige "aktiv / Bereitschaft".
 */
$multi = $gwmode && !empty($status['multi']) && is_array($status['gws'] ?? null);
$gwst = $multi ? $status['gws'] : array();
$ncontrol = 0;
foreach ($gwst as $gs) {
	if (is_array($gs) && ($gs['gwstate'] ?? '') === 'control') {
		$ncontrol++;
	}
}
/* Gateway, dessen Paar ein anderer Prozess regelt (gemeinsames Limiter-Paar) */
function scg_arp_shared_by($gwn, $gwst) {
	foreach ($gwst as $cn => $gs) {
		if ($cn !== $gwn && is_array($gs) && in_array($gwn, (array)($gs['gws'] ?? array()), true)) {
			return $cn;
		}
	}
	return null;
}
/* Zustand eines Gateway-Prozesses: array(Text, Bootstrap-Label-Klasse) */
function scg_arp_gwstate($gs) {
	switch (is_array($gs) ? ($gs['gwstate'] ?? '') : 'off') {
		case 'control':
			return array(scg_t('controlling'), 'success');
		case 'idle':
			return array(scg_t('idle'), 'default');
		case 'sleeping':
			return array(scg_t('pings sleeping'), 'default');
		case 'down':
			return array(scg_t('gateway down'), 'danger');
		case 'paused':
			return array(scg_t('paused'), 'warning');
		case 'off':
			return array(scg_t('off'), 'default');
	}
	return array(scg_t('unknown'), 'default');
}
/* kbit/s als Mbit/s-Text (kleine Werte mit zwei Nachkommastellen) */
function scg_arp_mbit($kbit) {
	$m = floatval($kbit) / 1000;
	return (string)round($m, $m < 10 ? 2 : 1);
}
if ($gwmode) {
	/* Auswahl je Gateway ohne Datenvolumen */
	$tsgws = array();
	foreach ($gwprof as $gwn => $gp) {
		if (empty($gp['cap'])) {
			$tsgws[$gwn] = scg_ts_selection($gwn);
		}
	}
	$tssel = null;
} else {
	$tssel = scg_ts_selection(null);
}
$tsbusy = scg_ts_select_running();

include("head.inc");

if ($input_errors) {
	print_input_errors($input_errors);
}
foreach ($msgs as $m) {
	print_info_box(h($m), 'success');
}

scg_tabs('autorate');

/* Reflektor-Auswahl als HTML; $gw = Gateway (Modus "gateway"), Knopf schickt ts_select_gw */
function scg_arp_tssel_html($tssel, $tsbusy, $gw) {
	$o = '';
	if ($tssel && !empty($tssel['chosen'])) {
		$o .= h($tssel['country'] ?: '-') . ' &middot; ' . h(date('Y-m-d H:i', (int)$tssel['t'])) . ' &middot; ' .
			scg_t('%d tested, %d answered', (int)$tssel['tested'], (int)$tssel['answered']);
		if (($tssel['country_from'] ?? '') === 'previous') {
			$o .= ' (' . scg_t('country lookup failed, country of the last selection used') . ')';
		}
		if (($tssel['src'] ?? '') === 'subregion') {
			$o .= ' (' . scg_t('too few in the country, region added') . ')';
		} elseif (($tssel['src'] ?? '') === 'world') {
			$o .= ' (' . scg_t('country unknown or too few entries, worldwide list') . ')';
		}
		if (!empty($tssel['err'])) {
			$o .= ' <span class="text-danger">&middot; ' . h($tssel['err']) . '</span>';
		}
		$o .= '<ul style="margin-bottom:6px">';
		foreach ($tssel['chosen'] as $c) {
			$o .= '<li>' . h($c['ip']) . ' &middot; ' . h($c['rtt']) . ' ms' . (($c['descr'] ?? '') !== '' ? ' &middot; ' . h($c['descr']) : '') .
				(($c['city'] ?? '') !== '' ? ' (' . h($c['city']) . ')' : '') . '</li>';
		}
		$o .= '</ul>';
	} elseif ($tssel && !empty($tssel['err'])) {
		$o .= '<span class="text-danger">' . h($tssel['err']) . '</span>';
	} else {
		$o .= '<span class="text-muted">' . scg_t('none yet') . '</span>';
	}
	if ($tsbusy) {
		$o .= ' <span class="text-info scg-tsbusy"><i class="fa-solid fa-spinner fa-spin"></i> ' . scg_t('selection running') . '</span>';
	}
	$o .= ' <button type="submit" form="scg_tsselect" class="btn btn-xs btn-default" style="margin-left:10px"' .
		($gw !== null ? ' name="ts_select_gw" value="' . h($gw) . '"' : '') . ($tsbusy ? ' disabled' : '') .
		'><i class="fa-solid fa-magnifying-glass"></i> ' . scg_t('Select reflectors now') . '</button>';
	return $o;
}

function dir_rows($d, $label, $a, $pipes) {
	$c = $a[$d];
	$o = '<tr><td><b>' . h($label) . '</b></td><td><select class="form-control scg-pipe" name="' . $d . '_pipe" data-dir="' . $d . '">';
	$o .= '<option value="">- ' . scg_t('not controlled') . ' -</option>';
	foreach ($pipes as $pn => $pd) {
		$mbit = scg_ar_pipe_cfg_mbit($pn);
		$o .= '<option value="' . h($pn) . '" data-mbit="' . h($mbit) . '"' . ($pn === $c['pipe'] ? ' selected' : '') . '>' .
			h($pn) . ($pd['bw'] ? ' (' . h($pd['bw']) . ')' : '') . '</option>';
	}
	$o .= '</select></td>';
	foreach (array('min', 'base', 'max') as $k) {
		$o .= '<td><input class="form-control" type="text" name="' . $d . '_' . $k . '" id="' . $d . '_' . $k . '" value="' . h($c[$k]) . '"></td>';
	}
	$o .= '<td><button type="button" class="btn btn-sm btn-default scg-fill" data-dir="' . $d . '" title="' .
		h(scg_t('Calculate minimum, base and maximum from the bandwidth of the selected limiter (5 %% but at least 1 Mbit/s / 100 %% / 100 %%, upload base 50 %%)', '')) . '">' .
		'<i class="fa-solid fa-wand-magic-sparkles"></i> ' . scg_t('From limiter') . '</button></td>';
	return $o . '</tr>';
}
?>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title">Status</h2></div>
	<div class="panel-body">
		<?php if ($running): ?>
			<span class="text-success"><i class="fa-solid fa-circle-check"></i> <?=scg_t('Service running')?></span>
		<?php else: ?>
			<span class="text-muted"><i class="fa-solid fa-circle-stop"></i> <?=scg_t('Service stopped')?></span>
		<?php endif; ?>
		<?php if ($status): ?>
			&nbsp;&middot;&nbsp; Pinger: <?=h($status['mode'])?><?=$status['err'] ? ' <small class="text-muted">(' . h($status['err']) . ')</small>' : ''?>
			<?php if ($multi): ?>
				&nbsp;&middot;&nbsp; <b><?=h(scg_t('Queues per gateway: %d Autorate processes, %d of them controlling (carrying traffic)', count($gwst), $ncontrol))?></b>
				<?php if (is_string($status['primary'] ?? null) && $status['primary'] !== ''): ?><small class="text-muted">(<?=h(scg_t('default route via %s', $status['primary']))?>)</small><?php endif; ?>
			<?php else: ?>
			<?php foreach ((array)($status['dirs'] ?? array()) as $d => $x): ?>
				&nbsp;&middot;&nbsp; <?=$d == 'down' ? 'Download' : 'Upload'?>: <b><?=h(round($x['shaper'] / 1000, 1))?> Mbit/s</b> (<?=h(scg_ar_state_text($x['state']))?>)
			<?php endforeach; ?>
			<?php endif; ?>
			<?php if (!$multi && !empty($status['gwmode'])): ?>
				&nbsp;&middot;&nbsp; <?=scg_t('Active gateway')?>: <b><?=h($status['gwactive'] ?? '-')?></b>
				<?php if (!empty($status['gwcap'])): ?><span class="label label-warning"><?=scg_t('data cap')?></span><?php endif; ?>
				<?php if (!empty($status['sleeping'])): ?><span class="label label-default"><?=scg_t('pings sleeping (line idle)')?></span><?php endif; ?>
			<?php endif; ?>
			<?php if (!empty($status['failover'])): ?>
				&nbsp;&middot;&nbsp; <span class="label label-warning"><?=h(scg_t('Failover: default route via %s', $status['failover']['descr']))?></span>
				<small><?=$status['failover']['profile'] === 'backup' ? scg_t('backup values active') : scg_t('control paused')?></small>
			<?php endif; ?>
		<?php endif; ?>
		&nbsp;&middot;&nbsp; <a href="status_limiters_live.php"><?=scg_t('Live view')?></a>
		<form method="post" action="firewall_shaper_autorate.php" style="display:inline">
			<input type="hidden" name="act" value="restart">
			<button type="submit" class="btn btn-xs btn-default" style="margin-left:10px"><i class="fa-solid fa-arrows-rotate"></i> <?=scg_t('Restart')?></button>
		</form>
	</div>
</div>

<form method="post" action="firewall_shaper_autorate.php">
<input type="hidden" name="act" value="save">

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title">Autorate</h2></div>
	<div class="panel-body">
		<label><input type="checkbox" name="enable" value="1" <?=!empty($a['enable']) ? 'checked' : ''?>> <?=scg_t('Enable Autorate')?></label>
		&nbsp;&nbsp;
		<label><input type="checkbox" name="monitor" value="1" <?=!empty($a['monitor']) ? 'checked' : ''?>> <?=scg_t('Measure latency even when Autorate is off (for Limiter Live)')?></label>
		&nbsp;&nbsp;
		<label><input type="checkbox" name="aqmfix" value="1" <?=!empty($a['aqmfix']) ? 'checked' : ''?>> <?=scg_t('Repair CoDel automatically')?></label>
		<p class="help-block"><?=scg_t('The service continuously measures the ping time to the targets below. If it rises well above the learned base latency under load, traffic is queuing at the provider: the limiter is then lowered just below the throughput currently achieved, so that <i>your</i> limiter is the narrowest point again and the weights take effect. With a free line it is raised step by step up to the maximum; when idle it slowly moves towards the base value. The limiter bandwidth in the configuration stays unchanged; only the running value is changed.')?></p>
		<p class="help-block"><?=scg_t('<b>Repair CoDel automatically:</b> when pfSense reloads the limiters while traffic is running (for example during gateway events), the kernel rejects CoDel on busy queues ("flowset busy"); they then run as tail drop with much higher latency. The service checks this every 30 s and re-creates the affected limiters (traffic through them pauses for a moment), at most once every 10 minutes. Works while the service runs (Autorate or latency measurement on).')?></p>
		<?php if ($gwmode): ?>
		<h4><?=scg_t('Autorate per gateway')?></h4>
		<?php if (!$gwprof): ?>
			<p class="text-warning"><?=scg_t('No gateway has limiters yet. Assign limiters to the gateways in the Class Generator (Limiters per gateway).')?></p>
		<?php else: ?>
		<div class="table-responsive">
		<table class="table table-condensed scg-gwtable">
			<thead>
				<tr><th rowspan="2"><?=scg_t('Gateway')?></th><th rowspan="2">Limiter</th><th rowspan="2"><?=scg_t('On')?></th>
					<th colspan="3" class="text-center">Download (Mbit/s)</th><th colspan="3" class="text-center">Upload (Mbit/s)</th><th rowspan="2"><?=scg_t('Ping method')?></th></tr>
				<tr><?php for ($i = 0; $i < 2; $i++): ?><th><?=scg_t('Min.')?></th><th><?=scg_t('Base')?></th><th><?=scg_t('Max.')?></th><?php endfor; ?></tr>
			</thead>
			<tbody>
			<?php $gi = 0; foreach ($gwprof as $gwn => $gp): ?>
				<tr>
					<td><b><?=h($gwn)?></b> <small class="text-muted"><?=h($gp['descr'])?></small><br>
						<?php if ($multi): ?>
							<?php $gs = $gwst[$gwn] ?? null; $shared = is_array($gs) ? null : scg_arp_shared_by($gwn, $gwst); ?>
							<?php if ($shared !== null): ?>
								<span class="label label-default"><?=h(scg_t('limiters controlled with %s', $shared))?></span>
							<?php else: list($stxt, $scls) = scg_arp_gwstate($gs); ?>
								<span class="label label-<?=$scls?> scg-gwstate" data-gw="<?=h($gwn)?>"><?=h($stxt)?></span>
							<?php endif; ?>
						<?php elseif ($running && !empty($status['gwmode'])): ?>
							<?php if ($gwn === $gwactive): ?><span class="label label-success"><?=scg_t('active')?></span><?php else: ?><span class="label label-default"><?=scg_t('standby')?></span><?php endif; ?>
						<?php else: ?>
							<span class="label label-default scg-gwstate" data-gw="<?=h($gwn)?>"><?=scg_t('off')?></span>
						<?php endif; ?>
						<?php if ($gp['cap']): ?><span class="label label-warning"><?=scg_t('data cap')?></span><?php endif; ?>
						<?php if ($multi && is_array($gs) && !empty($gs['dirs'])): ?>
							<?php foreach (array('down' => '&darr;', 'up' => '&uarr;') as $d => $arr): if (!isset($gs['dirs'][$d])) continue; $x = $gs['dirs'][$d]; ?>
								<br><small class="scg-gwnow" style="white-space:nowrap"><?=$arr?> <b><?=h(scg_arp_mbit($x['shaper'] ?? 0))?></b> Mbit/s<?php if (!empty($x['learnbase']) && isset($x['learned'])): ?> <span class="text-muted">(<?=h(scg_t('learned %s', scg_arp_mbit($x['learned'])) . (!empty($x['recovering']) ? ', ' . scg_t('recovering') : ''))?>)</span><?php endif; ?></small>
							<?php endforeach; ?>
						<?php endif; ?>
						<input type="hidden" name="gwp[<?=$gi?>][name]" value="<?=h($gwn)?>"></td>
					<td><small><?=h($gp['pipes']['down'])?><br><?=h($gp['pipes']['up'])?></small></td>
					<td><input type="checkbox" name="gwp[<?=$gi?>][enable]" value="1" <?=$gp['enable'] ? 'checked' : ''?>></td>
					<?php foreach (array('down', 'up') as $d): $mb = scg_ar_pipe_cfg_mbit($gp['pipes'][$d]); ?>
						<?php foreach (array('min', 'base') as $k): ?>
							<td><input class="form-control input-sm" style="min-width:5em" type="text" name="gwp[<?=$gi?>][<?=$d?>_<?=$k?>]" value="<?=h($gp[$d][$k])?>"></td>
						<?php endforeach; ?>
							<td><input class="form-control input-sm" style="min-width:5em" type="text" readonly value="<?=h($gp[$d]['max'])?>"
								title="<?=h(scg_t('Bandwidth of the limiter %s (Firewall > Traffic Shaper > Limiters)', $gp['pipes'][$d]))?>"></td>
					<?php endforeach; ?>
					<td><small><?=$gp['cap'] ? scg_t('echo 1/s, only under load') : ((($a['pingmode'] ?? 'echo') === 'ts') ? scg_t('ICMP timestamp, reflectors') : scg_t('echo'))?></small></td>
				</tr>
			<?php $gi++; endforeach; ?>
			</tbody>
		</table>
		</div>
		<?php endif; ?>
		<p class="help-block"><?=scg_t('Every gateway with its own limiters and a check mark is controlled by its own Autorate process, whenever it is online or carries traffic; several gateways can be controlled at the same time (e.g. load balancing, or a gateway marked down that still carries traffic). pfSense decides which gateway a connection uses, the queues and Autorate follow. Each gateway has its own learned base and pings from its own address. Gateways without a check mark are only measured. A gateway reported down without traffic keeps its base value. With a data cap only the ping targets below are pinged, once per second, and only while the line carries traffic: after 30 s of idle line the pings sleep (throughput is read from the interface counters) and resume as soon as traffic starts. Reflectors, their selection and the latency probes are off for such a gateway. The latency probes run on the gateway that carries the default route.')?></p>
		<p class="help-block"><?=scg_t('<b>Maximum</b> is the bandwidth of the limiter (Firewall > Traffic Shaper > Limiters); change it there. Autorate never sets a limiter above it.')?></p>
		<?php else: ?>
		<table class="table table-condensed">
			<thead><tr><th><?=scg_t('Direction')?></th><th>Limiter</th><th><?=scg_t('Minimum (Mbit/s)')?></th><th><?=scg_t('Base (Mbit/s)')?></th><th><?=scg_t('Maximum (Mbit/s)')?></th><th></th></tr></thead>
			<tbody>
				<?=dir_rows('down', 'Download', $a, $pipes)?>
				<?=dir_rows('up', 'Upload', $a, $pipes)?>
			</tbody>
		</table>
		<?php endif; ?>
		<p class="help-block"><?=scg_t('<b>Minimum</b>: never lowered below this. Do not set it too high: if the line breaks down (e.g. during cable network faults), Autorate must be able to go below the actual rate. <b>Base</b>: start value and target when idle (with a learned base only for the very first run). <b>Maximum</b>: upper limit, typically the value at which the limiter prioritizes cleanly on a good line. Empty fields are prefilled from the limiter bandwidth when a limiter is selected (5 %% but at least 1 Mbit/s / 100 %% / 100 %%, upload base 50 %%); your own values are kept. <b>From limiter</b> recalculates all three values, because the limiter is usually already set to the value that prioritizes cleanly on a good line.', '')?></p>
		<?php $imode = scg_ar_idlemode($a); ?>
		<div style="margin-top:12px"><b><?=scg_t('When the line is quiet, return to')?></b></div>
		<div class="radio" style="margin-top:4px"><label><input type="radio" name="idlemode" value="learned" <?=$imode === 'learned' ? 'checked' : ''?>> <?=scg_t('Learned base, which slowly returns to the base (recommended)')?></label></div>
		<div class="radio"><label><input type="radio" name="idlemode" value="base" <?=$imode === 'base' ? 'checked' : ''?>> <?=scg_t('Base, quickly (like cake-autorate on OpenWrt)')?></label></div>
		<div class="radio"><label><input type="radio" name="idlemode" value="limiter" <?=$imode === 'limiter' ? 'checked' : ''?>> <?=scg_t('Limiter bandwidth, quickly')?></label></div>
		<p class="help-block"><?=scg_t('<b>Base, quickly</b>: as soon as the line carries little load without congestion, the limit returns to the base within a few seconds, like cake-autorate on OpenWrt. <b>Limiter bandwidth, quickly</b>: the same, but back to the bandwidth configured in the limiter (Firewall > Traffic Shaper > Limiters), within minimum and maximum. A quick return gives the next transfer the full rate at once; on a congested line it fills the modem buffer for a few seconds until Autorate cuts again.')?></p>
		<p class="help-block"><b><?=scg_t('Learned base')?></b>: <?=scg_t('Autorate remembers the rate that last ran under load without congestion for a while, and starts the next upload or download there. After a congestion the learned base drops immediately. 5 minutes after the last congestion under load it returns slowly to the base entered above (about 30 minutes) while the line carries little load, so a congestion from hours ago does not slow down the next transfer. Short latency spikes of an idle line pause this, they do not restart the 5 minutes.')?></p>
		<div class="alert alert-info" style="margin-bottom:10px"><?=scg_t('<b>Why a cautious start value?</b> If the start value is too high, every new transfer first fills the buffer in the modem until Autorate reacts. These seconds of high ping hit everyone: calls, games, page loads and running downloads. If it is too low, only the one transfer starts a little slower and ramps up within seconds. A few seconds of slower uploading for one is the much smaller price than a few seconds of congestion for all. This is especially true for the upload of cable connections, whose modem buffers are large.')?></div>
		<?=scg_limiter_hint_html()?>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Measurement and control')?></h2></div>
	<div class="panel-body">
		<div class="row">
			<div class="col-sm-4 form-group">
				<label><?=scg_t('Ping type')?></label>
				<select class="form-control" name="pingmode" id="pingmode">
					<option value="echo" <?=($a['pingmode'] ?? 'echo') !== 'ts' ? 'selected' : ''?>><?=scg_t('Echo (round-trip time)')?></option>
					<option value="ts" <?=($a['pingmode'] ?? 'echo') === 'ts' ? 'selected' : ''?>><?=scg_t('ICMP timestamp (upload and download delay separately)')?></option>
				</select>
			</div>
			<div class="col-sm-8 form-group">
				<span class="help-block"><?=scg_t('<b>Echo</b> measures only the round trip: with congestion Autorate cannot tell which direction is full and lowers every direction that is at least half loaded. <b>ICMP timestamp</b> asks reflectors for their clock time when the request arrived and when the reply left. From that Autorate splits the delay into upload and download and lowers only the congested direction; e.g. a full upload no longer cuts the download.')?></span>
			</div>
			<div class="col-sm-12 form-group">
				<label><?=scg_t('Ping targets (IPv4)')?></label>
				<input class="form-control" type="text" name="reflectors" value="<?=h($a['reflectors'])?>">
				<span class="help-block"><?=scg_t('Two or three reliable targets behind the provider. Congestion is detected when several of the latest samples are above the threshold; a single slow target triggers nothing.')?> <?=scg_t('With ICMP timestamp these targets stay in use as fallback (when no reflector answers) and as the reference for the latency per interface.')?></span>
			</div>
		</div>
		<div class="row scg-ts">
			<div class="col-sm-3 form-group">
				<label><?=scg_t('Reflector country')?></label>
				<input class="form-control" type="text" name="ts_country" maxlength="2" placeholder="<?=h(scg_t('automatic'))?>" value="<?=h($a['ts_country'] ?? '')?>">
				<span class="help-block"><?=scg_t('Two-letter code (e.g. NL). Empty: the country of the WAN connection (from the Cloudflare trace).')?></span>
			</div>
			<div class="col-sm-9 form-group">
				<label><?=scg_t('Fixed reflectors (IPv4, optional)')?></label>
				<input class="form-control" type="text" name="ts_manual" value="<?=h($a['ts_manual'] ?? '')?>">
				<span class="help-block"><?=scg_t('Empty: automatic selection. The pfSense loads the reflector list from github.com/tievolu/timestamp-reflectors once a week (about 15 MB, only the entries of the country are kept), tests 100 random entries and uses the %d with the lowest, stable ping time, preferably from different networks. Lowest ping time from this connection means closest to its gateway. Reflectors that stop answering are replaced; the selection is renewed daily.', SCG_AR_TS_COUNT)?></span>
			</div>
			<div class="col-sm-12">
				<?php if (!$gwmode): ?>
				<b><?=scg_t('Current selection')?>:</b>
				<?=scg_arp_tssel_html($tssel, $tsbusy, null)?>
				<?php elseif (!$tsgws): ?>
				<span class="text-muted"><?=scg_t('No gateway without data cap: reflectors are not used.')?></span>
				<?php else: foreach ($tsgws as $gwn => $gsel): ?>
				<div class="scg-tsgw" data-gw="<?=h($gwn)?>" style="margin-bottom:6px">
					<b><?=h(scg_t('Current selection for %s', $gwn))?>:</b>
					<?=scg_arp_tssel_html($gsel, scg_ts_select_running($gwn), $gwn)?>
				</div>
				<?php endforeach; endif; ?>
			</div>
		</div>
		<div class="row">
			<div class="col-sm-3 form-group">
				<label><?=scg_t('Measure throughput at')?></label>
				<?php if ($gwmode): ?>
				<select class="form-control" name="gwwanif">
					<option value="iface" <?=($a['wanif'] ?? '') !== 'limiter' ? 'selected' : ''?>><?=scg_t('interfaces of each gateway')?></option>
					<option value="limiter" <?=($a['wanif'] ?? '') === 'limiter' ? 'selected' : ''?>><?=scg_t('limiter counters only')?></option>
				</select>
				<?php else: ?>
				<select class="form-control" name="wanif">
					<option value="" <?=($a['wanif'] ?? '') === '' ? 'selected' : ''?>><?=scg_t('automatic (first WAN)')?></option>
					<?php foreach (get_configured_interface_with_descr() as $wif => $wdescr): if (scg_if_kind($wif, scg_if_real($wif)) !== 'wan') continue; ?>
						<option value="<?=h($wif)?>" <?=($a['wanif'] ?? '') === $wif ? 'selected' : ''?>><?=h($wdescr)?></option>
					<?php endforeach; ?>
					<option value="limiter" <?=($a['wanif'] ?? '') === 'limiter' ? 'selected' : ''?>><?=scg_t('limiter counters only')?></option>
				</select>
				<?php endif; ?>
				<span class="help-block"><?=scg_t('At the WAN, traffic that does not pass through the limiters is counted too. VPN tunnels are not offered: their traffic already runs over the WAN.')?></span>
			</div>
			<div class="col-sm-3 form-group">
				<label><?=scg_t('Ping interval per target (ms)')?></label>
				<input class="form-control" type="text" name="interval" value="<?=h($a['interval'])?>">
			</div>
			<div class="col-sm-3 form-group">
				<label><?=scg_t('Congestion threshold (ms)')?></label>
				<input class="form-control" type="text" name="threshold" value="<?=h($a['threshold'])?>">
				<span class="help-block"><?=scg_t('Increase above the base latency.')?></span>
			</div>
		</div>
		<div class="row">
			<div class="col-sm-4 form-group">
				<label><?=scg_t('Decrease on congestion (factor)')?></label>
				<input class="form-control" type="text" name="decfactor" value="<?=h($a['decfactor'])?>">
				<span class="help-block"><?=scg_t('New rate = achieved throughput &times; factor.')?></span>
			</div>
			<div class="col-sm-4 form-group">
				<label><?=scg_t('Increase per tick (%%)', '')?></label>
				<input class="form-control" type="text" name="incstep" value="<?=h($a['incstep'])?>">
			</div>
			<div class="col-sm-4 form-group">
				<label><?=scg_t('Control tick (ms)')?></label>
				<input class="form-control" type="text" name="tick" value="<?=h($a['tick'])?>">
			</div>
		</div>
	</div>
</div>

<?php if (!$gwmode): ?>
<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Backup line (failover)')?></h2></div>
	<div class="panel-body">
		<p class="help-block"><?=scg_t('If the default route goes through another WAN (e.g. a gateway group fails over from cable to LTE/5G), Autorate notices it within about 10 s. With values below it keeps controlling the same limiters within the limits of the backup line, with its own learned base; the class weights then also work on the backup line. Without values control pauses while the backup line is active. In both cases only the ping targets above are pinged, once per second; reflectors and latency probes pause to save data volume. The speed test only runs on the measured WAN anyway.')?></p>
		<table class="table table-condensed">
			<thead><tr><th><?=scg_t('Direction')?></th><th><?=scg_t('Minimum (Mbit/s)')?></th><th><?=scg_t('Base (Mbit/s)')?></th><th><?=scg_t('Maximum (Mbit/s)')?></th></tr></thead>
			<tbody>
			<?php foreach (array('down' => 'Download', 'up' => 'Upload') as $d => $lbl): ?>
				<tr><td><b><?=$lbl?></b></td>
				<?php foreach (array('min', 'base', 'max') as $k): ?>
					<td><input class="form-control" type="text" name="bk_<?=$d?>_<?=$k?>" value="<?=h($a['bk'][$d][$k] ?? '')?>"></td>
				<?php endforeach; ?>
				</tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<p class="help-block"><?=scg_t('Rules of your own that put the traffic of the backup WAN into further limiters still apply on top; the smaller limit wins.')?></p>
	</div>
</div>
<?php endif; ?>

<nav class="action-buttons">
	<button type="submit" class="btn btn-primary"><i class="fa-solid fa-save"></i> <?=scg_t('Save')?></button>
</nav>
</form>
<form method="post" action="firewall_shaper_autorate.php" id="scg_tsselect"><input type="hidden" name="act" value="tsselect"></form>

<script type="text/javascript">
//<![CDATA[
events.push(function() {
	/* Calculate values from the bandwidth of the selected limiter */
	function fill(d, overwrite) {
		var mbit = parseFloat($('select[name="' + d + '_pipe"]').find(':selected').data('mbit')) || 0;
		if (!mbit) return;
		/* Upload: vorsichtiger Startwert (50 %), Download: 100 % */
		var v = { min: 0.05, base: (d === 'up' ? 0.5 : 1.0), max: 1.0 };
		$.each(v, function(k, f) {
			var el = $('#' + d + '_' + k);
			var r = mbit < 10 ? 1000 : 10;
			var x = mbit * f;
			/* Minimum: 5 %, aber mindestens 1 Mbit/s (sofern der Limiter groesser ist) */
			if (k === 'min') x = Math.min(mbit, Math.max(x, 1));
			if (overwrite || $.trim(el.val()) === '') el.val(Math.round(x * r) / r);
		});
	}
	/* Reflector fields only with ICMP timestamp */
	function tsToggle() { $('.scg-ts').toggle($('#pingmode').val() === 'ts'); }
	$('#pingmode').on('change', tsToggle);
	tsToggle();
	/* On change only fill empty fields, own values are kept */
	$('.scg-pipe').on('change', function() { fill($(this).data('dir'), false); });
	/* Button: always recalculate */
	$('.scg-fill').on('click', function() { fill($(this).data('dir'), true); });
	/* Reflector selection running: check every 3 s, reload the page when it has finished */
	if ($('.scg-tsbusy').length) {
		var tsPoll = setInterval(function() {
			$.getJSON('firewall_shaper_autorate.php?tsbusy=1', function(r) {
				if (r && !r.busy) {
					clearInterval(tsPoll);
					window.location.href = 'firewall_shaper_autorate.php';
				}
			});
		}, 3000);
	}
});
//]]>
</script>

<?php include("foot.inc"); ?>
