<?php
/*
 * shaperclassgen.inc
 *
 * Shaper Class Generator for pfSense
 * Legt die 7 Klassen des pfSense-Traffic-Shaper-Wizards als Limiter-Child-Queues
 * (dummynet, WF2Q+) unter manuell angelegten Limitern an und erzeugt die
 * Floating-Match-Regeln mit den Port-Listen des Wizards.
 *
 * Die Matching-Listen (Spiele, P2P, VoIP, sonstige Anwendungen) stammen aus
 * src/usr/local/www/wizards/traffic_shaper_wizard_multi_all.inc des
 * pfSense-Projekts (Apache License 2.0, Copyright (c) Rubicon Communications,
 * LLC (Netgate) und Mitwirkende). Offensichtliche Fehler der Vorlage wurden
 * korrigiert (z. B. SMB-Portbereich, doppelte Battle.net-Eintraege).
 *
 * Licensed under the Apache License, Version 2.0
 */

require_once("config.inc");
require_once("util.inc");
require_once("interfaces.inc");
require_once("shaper.inc");
require_once("filter.inc");
require_once("/usr/local/pkg/shaperclassgen_i18n.inc");

define('SCG_DN_RULES', '/tmp/rules.limiter');
define('SCG_VERSION', '0.7.29');
define('SCG_BACKUP', '/conf/shaperclassgen.json');
/* Signal an den Autorate-Dienst: Konfiguration, Limiter und Probe-Kanaele neu einlesen */
define('SCG_AR_RELOAD', '/var/run/scg_autorate.reload');
define('SCG_PFCTL', '/sbin/pfctl');
/* Zeitpunkt des letzten "Generate / Update": aeltere States haben evtl. keine Queue */
define('SCG_APPLIED', '/var/db/scg_applied');
define('SCG_CONNS_SNAP', '/var/run/scg_conns.json');
define('SCG_UNSHAPED_SNAP', '/var/run/scg_unshaped.json');
define('SCG_QTAG', '[SCG]');      /* Prefix der Queue-Beschreibung */
/*
 * Queue-Laenge fuer CoDel-Klassen ohne eigenen Wert (Issue #41): pfSense nimmt
 * sonst 50 Plaetze, damit wirken die Gewichte bei hoher Bandbreite kaum.
 * CoDel haelt die Queue trotzdem kurz. Tail-Drop-Klassen behalten 50.
 */
define('SCG_QLIMIT_CODEL', 1000);
define('SCG_QLIMIT_MAX', 10000);   /* groesster erlaubter Wert; dummynet speichert 32 bit, pfSense hebt pipe_slot_limit mit */
define('SCG_RTAG', 'SCG:');       /* Prefix der Regelbeschreibung bis 0.1.2 */
define('SCG_RTAG2', 'SCG Pipe ');  /* Prefix ab 0.1.3: zeigt die Limiter-Pipes */
define('SCG_GW_DEFAULT', '@default');  /* 'follow'-Ziel: Standard-Gateway der pfSense statt einer Gruppe */
define('SCG_RTAG3', 'SCG Gate ');  /* Gateway-Regeln (0.7.0, Modus "gateway") */
define('SCG_GW_FOLLOW', '/var/db/scg_gw_follow.json');  /* VPN-Gateway => beim Anwenden benutztes Paar */
define('SCG_DESCR_MAX', 52);      /* pfSense-Grenze fuer Regelbeschreibungen */
define('SCG_CFG', 'installedpackages/shaperclassgen/settings');

/* ------------------------------------------------------------------ */
/* Config-Helfer (2.7+ config_*_path, sonst globales $config)          */
/* ------------------------------------------------------------------ */

function scg_cfg_get($path, $default = null) {
	if (function_exists('config_get_path')) {
		return config_get_path($path, $default);
	}
	global $config;
	$p = $config;
	foreach (explode('/', $path) as $k) {
		if (!is_array($p) || !array_key_exists($k, $p)) {
			return $default;
		}
		$p = $p[$k];
	}
	return $p;
}

/*
 * Konfiguration im laufenden Prozess neu einlesen (Autorate-Dienst nach
 * Aenderungen). pfSense 2.7+ hat config_read_file(); parse_config() gibt es
 * dort nicht mehr (fehlt z. B. in 2.9). Liefert true, wenn neu eingelesen.
 */
function scg_cfg_reload() {
	global $config;
	$ok = false;
	if (function_exists('config_read_file')) {
		$ok = @config_read_file(true, false) !== false;
	} elseif (function_exists('parse_config')) {
		$fresh = @parse_config(true);
		if (is_array($fresh) && !empty($fresh)) {
			$config = $fresh;
			$ok = true;
		}
	}
	if ($ok) {
		scg_alias_table_refresh();
	}
	return $ok;
}

/*
 * pfSense resolves aliases through a table that each PHP process builds once
 * when config.inc is loaded. Aliases created later in the same process are
 * "unresolvable" for filter_configure_sync() and their rules are skipped.
 */
function scg_alias_table_refresh() {
	if (function_exists('alias_make_table')) {
		alias_make_table();
	}
}

/*
 * Reload the firewall in this process, with the current aliases. Returns the
 * text of pfSense's notice if pf rejected the new ruleset during this reload
 * (the firewall then keeps running the previous rules), else null.
 */
function scg_filter_reload_sync() {
	scg_alias_table_refresh();
	$t0 = time();
	if (function_exists('filter_configure_sync')) {
		filter_configure_sync();
	} else {
		filter_configure();
	}
	$e = scg_filter_load_error();
	return ($e !== null && $e['t'] >= $t0 - 1) ? $e['text'] : null;
}

/*
 * pf rejected the last ruleset (issue #50)? pfSense then files the notice
 * "filter_load" ("There were error(s) loading the rules ...") and keeps the
 * previous rules. Resolved once a later reload finished ("Done" as the last
 * line of filter_reload_status, newer than the notice).
 * Returns array('t' => time of the notice, 'text' => notice) or null.
 */
function scg_filter_load_error($notices = null, $statusfile = '/var/run/filter_reload_status') {
	if ($notices === null) {
		if (!function_exists('get_notices')) {
			@include_once('notices.inc');
		}
		$notices = function_exists('get_notices') ? get_notices() : array();
	}
	$t = null;
	$text = '';
	foreach ((array)$notices as $time => $n) {
		if (is_array($n) && (($n['id'] ?? '') === 'filter_load') && ($t === null || (int)$time > $t)) {
			$t = (int)$time;
			/* pfSense stores the notice HTML-escaped; plain text here, escaped again on output */
			$text = html_entity_decode((string)($n['notice'] ?? ''), ENT_QUOTES | ENT_HTML5, 'UTF-8');
		}
	}
	if ($t === null) {
		return null;
	}
	$m = @filemtime($statusfile);
	if ($m !== false && $m > $t + 1) {
		$tail = (string)@file_get_contents($statusfile, false, null, max(0, (int)@filesize($statusfile) - 512));
		$lines = preg_split('/\R/', trim($tail));
		$last = trim((string)end($lines));
		$done = array('Done');
		if (function_exists('gettext')) {
			$done[] = gettext('Done');
		}
		if (in_array($last, $done, true)) {
			return null;
		}
	}
	return array('t' => $t, 'text' => $text);
}

/* Dem Autorate-Dienst melden, dass sich Regeln oder Limiter geaendert haben */
function scg_ar_signal() {
	@file_put_contents(SCG_AR_RELOAD, (string)microtime(true));
}

function scg_cfg_set($path, $value) {
	if (function_exists('config_set_path')) {
		config_set_path($path, $value);
		return;
	}
	global $config;
	$p = &$config;
	foreach (explode('/', $path) as $k) {
		if (!isset($p[$k]) || !is_array($p[$k])) {
			$p[$k] = array();
		}
		$p = &$p[$k];
	}
	$p = $value;
}

/* ------------------------------------------------------------------ */
/* Klassenschemata                                                     */
/* ------------------------------------------------------------------ */

/*
 * simple:  4 Klassen nach Verhalten (Standard fuer neue Installationen)
 * classic: die 7 Klassen des pfSense-Wizards (qACK heisst jetzt qControl)
 */
function scg_schemes() {
	return array(
		'simple' => 'Four classes by behaviour: real-time, interactive, default, bulk',
		'classic' => 'Seven classes like the pfSense traffic shaper wizard',
	);
}

function scg_scheme($s) {
	$sch = is_array($s) ? ($s['scheme'] ?? 'classic') : (string)$s;
	return isset(scg_schemes()[$sch]) ? $sch : 'classic';
}

function scg_classes($scheme = 'classic') {
	if (scg_scheme($scheme) == 'simple') {
		return array(
			'qRealtime'    => array('label' => 'qRealtime',    'weight' => 100, 'hint' => 'Small, latency-critical flows: telephony, games, DNS, NTP, ICMP'),
			'qInteractive' => array('label' => 'qInteractive', 'weight' => 50,  'hint' => 'Interactive (SSH, RDP, VNC, TeamSpeak ...)'),
			'qDefault'     => array('label' => 'qDefault',     'weight' => 20,  'hint' => 'Everything not assigned to a class'),
			'qBulk'        => array('label' => 'qBulk',        'weight' => 2,   'hint' => 'Background: peer-to-peer, mail, bulk devices (backups, downloads), penalty box'),
		);
	}
	return array(
		'qControl'    => array('label' => 'qControl',    'weight' => 100, 'hint' => 'Network control traffic (DNS, ICMP, NTP); formerly qACK. True TCP ACK separation is not possible with limiters.'),
		'qVoIP'       => array('label' => 'qVoIP',       'weight' => 100, 'hint' => 'Telephony'),
		'qGames'      => array('label' => 'qGames',      'weight' => 60,  'hint' => 'Games'),
		'qOthersHigh' => array('label' => 'qOthersHigh', 'weight' => 40,  'hint' => 'Interactive (SSH, RDP, VNC ...)'),
		'qDefault'    => array('label' => 'qDefault',    'weight' => 20,  'hint' => 'Everything not assigned to a class'),
		'qOthersLow'  => array('label' => 'qOthersLow',  'weight' => 8,   'hint' => 'Mail, news, penalty box'),
		'qP2P'        => array('label' => 'qP2P',        'weight' => 3,   'hint' => 'Peer-to-Peer'),
	);
}

/* Rolle (Art des Verkehrs) -> Klasse im jeweiligen Schema */
function scg_role_class($scheme, $role) {
	$map = array(
		'classic' => array('control' => 'qControl', 'voip' => 'qVoIP', 'games' => 'qGames', 'interactive' => 'qOthersHigh',
			'default' => 'qDefault', 'low' => 'qOthersLow', 'p2p' => 'qP2P'),
		'simple' => array('control' => 'qRealtime', 'voip' => 'qRealtime', 'games' => 'qRealtime', 'interactive' => 'qInteractive',
			'default' => 'qDefault', 'low' => 'qBulk', 'p2p' => 'qBulk'),
	);
	return $map[scg_scheme($scheme)][$role] ?? '';
}

/* Reihenfolge der Match-Regeln: letzte passende Match-Regel gewinnt */
function scg_rule_order($scheme = 'classic') {
	if (scg_scheme($scheme) == 'simple') {
		return array('qBulk', 'qInteractive', 'qRealtime');
	}
	return array('qP2P', 'qOthersLow', 'qOthersHigh', 'qGames', 'qVoIP', 'qControl');
}

/* Klassen-Zuordnung beim Wechsel des Schemas */
function scg_scheme_map($from, $to) {
	if ($from == 'classic' && $to == 'simple') {
		return array('qControl' => 'qRealtime', 'qVoIP' => 'qRealtime', 'qGames' => 'qRealtime',
			'qOthersHigh' => 'qInteractive', 'qDefault' => 'qDefault', 'qOthersLow' => 'qBulk', 'qP2P' => 'qBulk');
	}
	if ($from == 'simple' && $to == 'classic') {
		return array('qRealtime' => 'qControl', 'qInteractive' => 'qOthersHigh', 'qDefault' => 'qDefault', 'qBulk' => 'qOthersLow');
	}
	return array();
}

/*
 * Wechselt das Klassenschema: Gewichte auf die Vorgaben des neuen Schemas,
 * AQM/Queue-Laenge von qDefault uebernommen, App-Zuordnungen umgeschluesselt.
 * Interfaces, Matchings und Adressen bleiben.
 */
function scg_switch_scheme($s, $to) {
	$from = scg_scheme($s);
	$to = scg_scheme($to);
	if ($from == $to) {
		return $s;
	}
	$map = scg_scheme_map($from, $to);
	$tmpl = $s['classes']['qDefault'] ?? array('aqm' => 'codel', 'qlimit' => '');
	$s['classes'] = array();
	foreach (scg_classes($to) as $c => $d) {
		$s['classes'][$c] = array('weight' => $d['weight'], 'aqm' => $tmpl['aqm'] ?? 'codel', 'qlimit' => $tmpl['qlimit'] ?? '');
	}
	foreach ($s['others'] as $k => $c) {
		$s['others'][$k] = ($c === '') ? '' : ($map[$c] ?? '');
	}
	$s['latclass'] = $map[$s['latclass'] ?? ''] ?? '';
	$s['scheme'] = $to;
	return $s;
}

function scg_prio_presets() {
	return array('high' => 1.0, 'mid' => 0.5, 'low' => 0.2);
}

/* ------------------------------------------------------------------ */
/* Matching-Listen aus dem Wizard                                      */
/* Format: array(Beschreibung, Protokoll, Startport, Endport)          */
/* ------------------------------------------------------------------ */

function scg_voip_list() {
	return array(
		'Generic' => array('label' => 'Generic (address only)', 'e' => array()),
		'Asterisk' => array('label' => 'Asterisk / Vonage / SIP', 'e' => array(
			array('SIP', 'udp', '5060', '5069'),
			array('RTP', 'udp', '10000', '20000'),
		)),
		'VoicePulse' => array('label' => 'VoicePulse', 'e' => array(
			array('VoicePulse-RTP', 'udp', '16384', '16482'),
			array('VoicePulse-IAX', 'udp', '4569', '4569'),
		)),
		'Panasonic' => array('label' => 'Panasonic TDA', 'e' => array(
			array('Panasonic1', 'udp', '8000', '8063'),
			array('Panasonic2', 'udp', '9300', '9301'),
			array('Panasonic3', 'udp', '2747', '2747'),
		)),
	);
}

function scg_games_list() {
	return array(
		'battlefield2' => array('label' => 'Battlefield 2', 'e' => array(
			array('BF2', 'udp', '1500', '4999'), array('BF2', 'tcp', '4711', '4711'),
			array('BF2', 'udp', '16567', '16567'), array('BF2', 'udp', '27900', '27900'),
			array('BF2', 'tcp', '28910', '28910'), array('BF2', 'udp', '29900', '29901'),
			array('BF2', 'tcp', '29900', '29901'), array('BF2', 'udp', '55123', '55125'))),
		'callofduty' => array('label' => 'Call of Duty', 'e' => array(
			array('CoD', 'tcp', '28960', '28960'), array('CoD', 'udp', '28960', '28960'))),
		'counterstrike' => array('label' => 'Counter-Strike', 'e' => array(
			array('CS-Titan', 'udp', '6003', '6003'), array('CS-Auth', 'udp', '7002', '7002'),
			array('CS-Master', 'udp', '27010', '27010'), array('CS-Mod', 'udp', '27011', '27011'),
			array('CS-Chat', 'udp', '27012', '27012'), array('CS-HL', 'udp', '27013', '27015'))),
		'deltaforce' => array('label' => 'Delta Force', 'e' => array(
			array('Delta', 'udp', '17478', '17488'))),
		'doom3' => array('label' => 'Doom 3', 'e' => array(
			array('DOOM3', 'udp', '27650', '27650'), array('DOOM3', 'udp', '27666', '27666'))),
		'empireearth' => array('label' => 'Empire Earth', 'e' => array(
			array('EE', 'tcp', '33335', '33336'), array('EE', 'udp', '33334', '33334'))),
		'everquest' => array('label' => 'EverQuest', 'e' => array(
			array('EQ', 'tcp', '1024', '6000'), array('EQ', 'tcp', '7000', '7000'),
			array('EQ', 'udp', '1024', '6000'), array('EQ', 'udp', '7000', '7000'))),
		'everquest2' => array('label' => 'EverQuest II', 'e' => array(
			array('EQ2', 'tcp', '7000', '7000'), array('EQ2', 'udp', '3016', '3021'),
			array('EQ2', 'udp', '9100', '9100'), array('EQ2', 'udp', '9700', '9703'),
			array('EQ2', 'udp', '32800', '33000'))),
		'farcry' => array('label' => 'Far Cry', 'e' => array(
			array('FarCry', 'tcp', '49001', '49002'), array('FarCry', 'udp', '49001', '49002'))),
		'gunzonline' => array('label' => 'GunZ Online', 'e' => array(
			array('GunZ', 'udp', '7700', '7700'))),
		'halflife' => array('label' => 'Half-Life', 'e' => array(
			array('HL', 'tcp', '27015', '27015'), array('HL', 'udp', '27650', '27650'),
			array('HL', 'udp', '27666', '27666'))),
		'halflife2' => array('label' => 'Half-Life 2', 'e' => array(
			array('HL2', 'tcp', '27020', '27050'), array('HL2', 'udp', '1200', '1200'),
			array('HL2', 'udp', '27000', '27015'))),
		'halo2' => array('label' => 'Halo 2 / Xbox Live', 'e' => array(
			array('Halo2', 'udp', '88', '88'), array('Halo2', 'udp', '3074', '3074'),
			array('Halo2', 'tcp', '3074', '3074'))),
		'lineage2' => array('label' => 'Lineage II', 'e' => array(
			array('L2', 'tcp', '2009', '2009'), array('L2', 'tcp', '2106', '2106'),
			array('L2', 'tcp', '7777', '7777'))),
		'planetside' => array('label' => 'PlanetSide', 'e' => array(
			array('PS', 'tcp', '7000', '7000'), array('PS', 'tcp', '7080', '7080'),
			array('PS', 'udp', '3016', '3021'), array('PS', 'udp', '45000', '45010'),
			array('PS', 'udp', '30000', '30500'))),
		'quakeiii' => array('label' => 'Quake III', 'e' => array(
			array('Q3', 'udp', '27910', '27919'))),
		'tigerwoods2004ps2' => array('label' => 'Tiger Woods 2004 (PS2)', 'e' => array(
			array('TW', 'udp', '3658', '3658'), array('TW', 'udp', '6000', '6000'),
			array('TW', 'tcp', '10300', '10301'))),
		'unrealtournament' => array('label' => 'Unreal Tournament', 'e' => array(
			array('UT', 'udp', '7777', '7787'), array('UT', 'tcp', '7777', '7787'))),
		'wolfet' => array('label' => 'Wolfenstein: ET', 'e' => array(
			array('WolfET', 'tcp', '27960', '27960'))),
		'battlenet' => array('label' => 'Battle.net (Blizzard)', 'e' => array(
			array('BattleNET', 'tcp', '6112', '6119'))),
		'worldofwarcraft' => array('label' => 'World of Warcraft', 'e' => array(
			array('WoW', 'tcp', '3724', '3724'), array('BattleNET', 'tcp', '6112', '6119'))),
		'archlord' => array('label' => 'ArchLord', 'e' => array(
			array('AL', 'tcp', '11000', '11000'), array('AL', 'tcp', '11002', '11002'),
			array('AL', 'tcp', '11008', '11008'))),
		'xbox360' => array('label' => 'Xbox 360', 'e' => array(
			array('xbox', 'udp', '88', '88'), array('xbox', 'udp', '3074', '3074'),
			array('xbox', 'tcp', '3074', '3074'))),
		/*
		 * Aktuelle Eintraege nach Herstellerangaben ('m' => 1). Nur Spielverkehr,
		 * keine Download-Ports. 5. Feld = Seite: dst (Server-Port), src (lokaler
		 * Port der Konsole), both.
		 * Quellen: Steam Support "Required Ports for Steam", PlayStation Support
		 * (WS-116520-5), Riot Support "Set up port forwarding", Activision
		 * Support "Ports used for Call of Duty games" (inkl. Xbox).
		 */
		'steam' => array('label' => 'Steam games (Valve servers, SDR, P2P, voice)', 'm' => 1, 'e' => array(
			array('Steam', 'udp', '27000', '27050'), array('Steam-P2P', 'udp', '3478', '3478'),
			array('Steam-P2P', 'udp', '4379', '4380'))),
		'psn' => array('label' => 'PlayStation Network (PS4/PS5)', 'm' => 1, 'e' => array(
			array('PSN', 'udp', '3478', '3479', 'both'), array('PSN', 'tcp', '3478', '3480'))),
		'xboxnet' => array('label' => 'Xbox network (Xbox One / Series)', 'm' => 1, 'e' => array(
			array('Xbox', 'udp', '3074', '3074', 'both'), array('Xbox', 'tcp', '3074', '3074', 'both'),
			array('Xbox', 'udp', '88', '88'))),
		'riot' => array('label' => 'Riot Games (LoL, VALORANT, TFT)', 'm' => 1, 'e' => array(
			array('Riot', 'udp', '5000', '5500'), array('Riot', 'udp', '7000', '8000'))),
		'cod' => array('label' => 'Call of Duty (BO6/BO7, Warzone, MW3)', 'm' => 1, 'e' => array(
			array('CoD', 'udp', '3074', '3074', 'both'), array('CoD', 'udp', '4379', '4380'),
			array('CoD', 'udp', '6112', '6119'), array('CoD', 'udp', '20500', '20500'),
			array('CoD', 'udp', '20510', '20510'), array('CoD', 'udp', '28960', '28960'))),
		/* Java Edition: TCP 25565 (Standard) plus haeufige Zusatzserver; Bedrock: UDP 19132/19133 (IPv4/IPv6) */
		'minecraft' => array('label' => 'Minecraft (Java + Bedrock)', 'm' => 1, 'e' => array(
			array('Minecraft', 'tcp', '25565', '25600'), array('Minecraft-BE', 'udp', '19132', '19133'))),
	);
}

/*
 * Netze von Spieleanbietern (ASN). Werden als URL-Table-Alias geladen und
 * nur fuer UDP ausser Port 443 verwendet: Downloads laufen ueber TCP bzw.
 * QUIC (UDP 443) und landen so nicht in der Echtzeit-Klasse.
 */
function scg_gamenet_presets() {
	return array(
		'valve' => array('label' => 'Steam / Valve (CS2, Dota 2, Deadlock, Steam Datagram Relay)', 'asn' => array(32590)),
		'riot' => array('label' => 'Riot Games', 'asn' => array(6507)),
		'blizzard' => array('label' => 'Blizzard / Battle.net', 'asn' => array(57976)),
		'sony' => array('label' => 'Sony Interactive Entertainment (PlayStation Network)', 'asn' => array(33353)),
	);
}

/* ------------------------------------------------------------------ */
/* Vorlagen: Spiele, Anwendungen, P2P als JSON importieren (Issue #33)  */
/* ------------------------------------------------------------------ */
define('SCG_TPL_FORMAT', 'shaperclassgen-template/1');
define('SCG_TPL_MAXSIZE', 65536);     /* Bytes je Datei */
define('SCG_TPL_MAXENTRIES', 64);

function scg_tpl_roles() {
	return array('control', 'voip', 'games', 'interactive', 'default', 'low', 'p2p');
}

/* Liste der eingebauten Eintraege einer Art */
function scg_tpl_builtin($kind) {
	return $kind === 'game' ? scg_games_list() : ($kind === 'p2p' ? scg_p2p_list() : scg_others_list());
}

/*
 * Eine Vorlage pruefen und vereinheitlichen. Liefert die Vorlage oder null
 * (Grund in $err).
 */
function scg_tpl_check($t, &$err) {
	$err = '';
	if (!is_array($t)) {
		$err = scg_t('not a template object');
		return null;
	}
	if (($t['format'] ?? '') !== SCG_TPL_FORMAT) {
		$err = scg_t('unknown format (expected %s)', SCG_TPL_FORMAT);
		return null;
	}
	$kind = (string)($t['kind'] ?? '');
	if (!in_array($kind, array('game', 'app', 'p2p'), true)) {
		$err = scg_t('kind must be game, app or p2p');
		return null;
	}
	$id = (string)($t['id'] ?? '');
	if (!preg_match('/^[a-z0-9][a-z0-9_-]{0,31}$/', $id)) {
		$err = scg_t('id must be 1-32 characters a-z, 0-9, _ and -');
		return null;
	}
	foreach (array('game', 'app', 'p2p') as $k) {
		if (isset(scg_tpl_builtin($k)[$id])) {
			$err = scg_t('id "%s" is a built-in entry', $id);
			return null;
		}
	}
	$label = trim((string)($t['label'] ?? ''));
	if ($label === '' || strlen($label) > 60 || preg_match('/[\x00-\x1f<>]/', $label)) {
		$err = scg_t('label missing, too long (max. 60) or with invalid characters');
		return null;
	}
	$role = (string)($t['role'] ?? ($kind === 'game' ? 'games' : ($kind === 'p2p' ? 'p2p' : 'default')));
	if (!in_array($role, scg_tpl_roles(), true)) {
		$err = scg_t('role must be one of: %s', implode(', ', scg_tpl_roles()));
		return null;
	}
	$entries = array();
	$list = $t['entries'] ?? null;
	if (!is_array($list) || !$list || count($list) > SCG_TPL_MAXENTRIES) {
		$err = scg_t('entries: 1 to %d needed', SCG_TPL_MAXENTRIES);
		return null;
	}
	foreach ($list as $i => $e) {
		$proto = is_array($e) ? (string)($e['proto'] ?? '') : '';
		$ports = is_array($e) ? trim((string)($e['ports'] ?? '')) : '';
		$side = is_array($e) ? (string)($e['side'] ?? 'dst') : '';
		if (!in_array($proto, array('tcp', 'udp', 'tcp/udp'), true) || !in_array($side, array('dst', 'src', 'both'), true) ||
		    !preg_match('/^(\d{1,5})(?:-(\d{1,5}))?$/', $ports, $m) || (int)$m[1] < 1 || (int)($m[2] ?? $m[1]) > 65535 ||
		    (int)$m[1] > (int)($m[2] ?? $m[1])) {
			$err = scg_t('entry %d: proto tcp, udp or tcp/udp, ports "N" or "N-M" (1-65535), side dst, src or both', $i + 1);
			return null;
		}
		$entries[] = array('proto' => $proto, 'ports' => $ports, 'side' => $side);
	}
	$asns = array();
	foreach ((array)($t['asns'] ?? array()) as $a) {
		if (!preg_match('/^(?:AS)?(\d{1,10})$/i', (string)$a, $m)) {
			$err = scg_t('invalid AS number: %s', (string)$a);
			return null;
		}
		$asns[] = (int)$m[1];
	}
	if ($asns && $kind !== 'game') {
		$err = scg_t('asns are only allowed for games');
		return null;
	}
	if (count($asns) > 16) {
		$err = scg_t('at most 16 AS numbers');
		return null;
	}
	return array('format' => SCG_TPL_FORMAT, 'kind' => $kind, 'id' => $id, 'label' => $label, 'role' => $role,
		'entries' => $entries, 'asns' => array_values(array_unique($asns)), 'note' => substr(trim((string)($t['note'] ?? '')), 0, 200));
}

/* JSON-Text einer Datei: ein Vorlagen-Objekt oder eine Liste davon. Liefert gueltige Vorlagen, Fehler in $errors */
function scg_tpl_parse($text, $fname, &$errors) {
	if (strlen($text) > SCG_TPL_MAXSIZE) {
		$errors[] = scg_t('%s: file too large (max. %d KB)', $fname, SCG_TPL_MAXSIZE / 1024);
		return array();
	}
	$j = json_decode($text, true);
	if (!is_array($j)) {
		$errors[] = scg_t('%s: not valid JSON', $fname);
		return array();
	}
	$list = isset($j['format']) ? array($j) : (array_keys($j) === range(0, count($j) - 1) ? $j : array($j));
	$out = array();
	foreach ($list as $t) {
		$c = scg_tpl_check($t, $err);
		if ($c === null) {
			$errors[] = scg_t('%s: %s', $fname, $err);
			continue;
		}
		$out[] = $c;
	}
	return $out;
}

/*
 * Vorlagen uebernehmen. Gleiche id: nur mit $replace ersetzen. Neue Spiele
 * und P2P-Eintraege werden gleich ausgewaehlt, neue Anwendungen bekommen die
 * Klasse ihrer Rolle.
 */
function scg_tpl_import($s, $list, $replace, &$msgs, &$errors) {
	$have = (array)($s['templates'] ?? array());
	foreach ($list as $t) {
		$id = $t['id'];
		if (isset($have[$id]) && !$replace) {
			$errors[] = scg_t('Template "%s" is already imported. Tick "Replace templates with the same id" to update it.', $id);
			continue;
		}
		if (isset($have[$id]) && $have[$id]['kind'] !== $t['kind']) {
			$s = scg_tpl_remove($s, $id);
		}
		$new = !isset($have[$id]) || $have[$id]['kind'] !== $t['kind'];
		$have[$id] = $t;
		if ($new) {
			if ($t['kind'] === 'game') {
				$s['games'] = array_values(array_unique(array_merge((array)$s['games'], array($id))));
			} elseif ($t['kind'] === 'p2p') {
				$s['p2p'] = array_values(array_unique(array_merge((array)$s['p2p'], array($id))));
			} else {
				$s['others'][$id] = scg_role_class($s, $t['role']);
			}
		}
		$msgs[] = scg_t($new ? 'Template "%s" imported.' : 'Template "%s" replaced.', $t['label']);
	}
	$s['templates'] = $have;
	return $s;
}

function scg_tpl_remove($s, $id) {
	unset($s['templates'][$id], $s['others'][$id]);
	$s['games'] = array_values(array_diff((array)$s['games'], array($id)));
	$s['p2p'] = array_values(array_diff((array)$s['p2p'], array($id)));
	return $s;
}

/*
 * Importierte Vorlagen einer Art im Format der eingebauten Listen:
 * id => array('label', 'm' => 1, 'tpl' => 1, 'role', 'def', 'e' => Eintraege).
 */
function scg_tpl_items($s, $kind) {
	$out = array();
	foreach ((array)($s['templates'] ?? array()) as $id => $t) {
		if (!is_array($t) || ($t['kind'] ?? '') !== $kind) {
			continue;
		}
		$e = array();
		$lbl = scg_short_label($t['label']);
		foreach ((array)$t['entries'] as $x) {
			$p = explode('-', $x['ports']);
			foreach ($x['proto'] === 'tcp/udp' ? array('tcp', 'udp') : array($x['proto']) as $pr) {
				$e[] = array($lbl, $pr, $p[0], $p[1] ?? $p[0], $x['side'] ?? 'dst');
			}
		}
		$out[(string)$id] = array('label' => $t['label'], 'm' => 1, 'tpl' => 1, 'role' => $t['role'], 'def' => $t['role'], 'e' => $e,
			'asns' => (array)($t['asns'] ?? array()));
	}
	return $out;
}

function scg_games_all($s) {
	return scg_games_list() + scg_tpl_items($s, 'game');
}
function scg_p2p_all($s) {
	return scg_p2p_list() + scg_tpl_items($s, 'p2p');
}
function scg_others_all($s) {
	return scg_others_list() + scg_tpl_items($s, 'app');
}

/* Eingebauten oder importierten Eintrag als Vorlage (Export) */
function scg_tpl_from_item($kind, $id, $d) {
	if (!empty($d['tpl'])) {
		return null;
	}
	$entries = array();
	$seen = array();
	foreach ($d['e'] as $e) {
		if (!in_array($e[1], array('tcp', 'udp'), true) || (string)$e[2] === '') {
			return null;  /* ICMP, GRE, ESP: keine Ports, nicht als Vorlage darstellbar */
		}
		$ports = ((string)$e[2] === (string)$e[3]) ? (string)$e[2] : "{$e[2]}-{$e[3]}";
		$side = $e[4] ?? 'dst';
		$k = "{$ports}|{$side}";
		if (isset($seen[$k]) && $entries[$seen[$k]]['proto'] !== $e[1]) {
			$entries[$seen[$k]]['proto'] = 'tcp/udp';
			continue;
		}
		$seen[$k] = count($entries);
		$x = array('proto' => $e[1], 'ports' => $ports);
		if ($side !== 'dst') {
			$x['side'] = $side;
		}
		$entries[] = $x;
	}
	$role = $kind === 'game' ? 'games' : ($kind === 'p2p' ? 'p2p' : (($d['def'] ?? '') !== '' ? $d['def'] : 'default'));
	return array('format' => SCG_TPL_FORMAT, 'kind' => $kind, 'id' => $id . '-copy', 'label' => $d['label'], 'role' => $role,
		'entries' => $entries, 'note' => 'Exported from the built-in list of ShaperClassGen ' . SCG_VERSION);
}

/* Export: eine importierte Vorlage, oder alle (eingebaute als Beispiele plus importierte) */
function scg_tpl_export($s, $id) {
	if ($id !== 'all') {
		$t = $s['templates'][$id] ?? null;
		return is_array($t) ? $t : null;
	}
	$out = array();
	foreach (array('game', 'app', 'p2p') as $kind) {
		foreach (scg_tpl_builtin($kind) as $k => $d) {
			if (isset($d['e']) && $d['e'] && ($t = scg_tpl_from_item($kind, $k, $d)) !== null) {
				$out[] = $t;
			}
		}
	}
	foreach ((array)($s['templates'] ?? array()) as $t) {
		$out[] = $t;
	}
	return $out;
}

/* Gewaehlte ASNs: Nummer => Bezeichnung */
function scg_gamenet_asns($s) {
	$out = array();
	$pre = scg_gamenet_presets();
	foreach ((array)($s['gamenets'] ?? array()) as $k) {
		if (isset($pre[$k])) {
			foreach ($pre[$k]['asn'] as $n) {
				$out[(int)$n] = scg_short_label($pre[$k]['label']);
			}
		}
	}
	/* ASNs ausgewaehlter Spiel-Vorlagen (Issue #33) */
	foreach (scg_tpl_items($s, 'game') as $k => $d) {
		if (in_array($k, (array)($s['games'] ?? array()), true)) {
			foreach ($d['asns'] as $n) {
				if (!isset($out[(int)$n])) {
					$out[(int)$n] = scg_short_label($d['label']);
				}
			}
		}
	}
	foreach (preg_split('/[\s,;]+/', trim((string)($s['gamenets_extra'] ?? ''))) as $t) {
		if (preg_match('/^(?:AS)?(\d{1,10})$/i', $t, $m) && !isset($out[(int)$m[1]])) {
			$out[(int)$m[1]] = 'AS' . $m[1];
		}
	}
	return $out;
}

function scg_gamenet_alias($asn) {
	return 'SCG_AS' . (int)$asn;
}

/*
 * Eigene Spielserver: IPs, Netze, Hostnamen oder Aliase. Ein einzelner
 * vorhandener Alias wird direkt verwendet, sonst legt das Paket den
 * Netz-Alias SCG_GAMESERVERS an (Hostnamen loest pfSense regelmaessig auf).
 * Rueckgabe: array(Zieladresse fuer die Regel, Alias-Eintraege oder null)
 */
function scg_gameservers($s) {
	$t = preg_split('/\s+/', trim((string)($s['gameservers'] ?? '')), -1, PREG_SPLIT_NO_EMPTY);
	if (!$t) {
		return array(null, null);
	}
	if (count($t) == 1 && function_exists('is_alias') && is_alias($t[0]) && $t[0] !== 'SCG_GAMESERVERS') {
		return array($t[0], null);
	}
	return array('SCG_GAMESERVERS', $t);
}

function scg_is_hostname($h) {
	return strlen($h) <= 253 && preg_match('/^(?=.*[a-z])([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9-]{2,63}$/i', $h);
}

function scg_p2p_list() {
	return array(
		'aimster' => array('label' => 'Aimster', 'e' => array(array('Aimster', 'tcp', '7668', '7668'))),
		'bittorrent' => array('label' => 'BitTorrent', 'e' => array(
			array('BitTorrent', 'tcp', '6881', '6999'), array('BitTorrent', 'udp', '6881', '6999'))),
		'buddyshare' => array('label' => 'BuddyShare', 'e' => array(array('BuddyShare', 'tcp', '7788', '7788'))),
		'cutemx' => array('label' => 'CuteMX', 'e' => array(array('CuteMX', 'tcp', '2340', '2340'))),
		'dcplusplus' => array('label' => 'DC++', 'e' => array(array('DC++', 'tcp', '1412', '1412'))),
		'dcc' => array('label' => 'IRC DCC', 'e' => array(array('dcc', 'tcp', '6666', '6668'))),
		'directconnect' => array('label' => 'DirectConnect', 'e' => array(array('DirectConnect', 'tcp', '412', '412'))),
		'directfileexpress' => array('label' => 'DirectFileExpress', 'e' => array(array('DFE', 'tcp', '1044', '1045'))),
		'edonkey2000' => array('label' => 'eDonkey2000', 'e' => array(array('eDonkey', 'tcp', '4661', '4665'))),
		'fasttrack' => array('label' => 'FastTrack', 'e' => array(array('FastTrack', 'tcp', '1214', '1214'))),
		'gnutella' => array('label' => 'Gnutella', 'e' => array(
			array('Gnutella', 'tcp', '6346', '6346'), array('Gnutella', 'udp', '6346', '6346'))),
		'grouper' => array('label' => 'Grouper', 'e' => array(array('grouper', 'tcp', '8038', '8039'))),
		'hotcomm' => array('label' => 'hotComm', 'e' => array(array('hotComm', 'tcp', '28864', '28865'))),
		'hotlineconnect' => array('label' => 'HotlineConnect', 'e' => array(array('Hotline', 'tcp', '5500', '5503'))),
		'imesh' => array('label' => 'iMesh', 'e' => array(array('iMesh', 'tcp', '4329', '4329'))),
		'napster' => array('label' => 'Napster', 'e' => array(array('Napster', 'tcp', '6699', '6701'))),
		'opennap' => array('label' => 'OpenNap', 'e' => array(array('OpenNap', 'tcp', '8888', '8889'))),
		'scour' => array('label' => 'Scour', 'e' => array(array('Scour', 'tcp', '8311', '8311'))),
		'shareaza' => array('label' => 'Shareaza', 'e' => array(array('Shareaza', 'tcp', '6346', '6346'))),
		'songspy' => array('label' => 'SongSpy', 'e' => array(array('SongSpy', 'tcp', '5190', '5190'))),
		'winmx' => array('label' => 'WinMX', 'e' => array(array('WinMX', 'tcp', '6699', '6699'))),
	);
}

/* 'def' = Standardrolle (siehe scg_role_class; '' = nicht matchen, faellt in qDefault) */
function scg_others_list() {
	return array(
		'msrdp' => array('label' => 'MS RDP', 'def' => 'interactive', 'e' => array(array('RDP', 'tcp', '3389', '3389'))),
		'vnc' => array('label' => 'VNC', 'def' => 'interactive', 'e' => array(array('VNC', 'tcp', '5900', '5930'))),
		'appleremotedesktop' => array('label' => 'Apple Remote Desktop', 'def' => '', 'e' => array(
			array('ARD', 'tcp', '3283', '3283'), array('ARD', 'tcp', '5900', '5900'),
			array('ARD', 'udp', '3283', '3283'), array('ARD', 'udp', '5900', '5900'))),
		'pcanywhere' => array('label' => 'pcAnywhere', 'def' => '', 'e' => array(
			array('pcany', 'tcp', '5631', '5631'), array('pcany', 'udp', '5632', '5632'))),
		'ssh' => array('label' => 'SSH', 'x' => 1, 'def' => 'interactive', 'e' => array(array('SSH', 'tcp', '22', '22'))),
		'teamspeak' => array('label' => 'TeamSpeak', 'def' => 'interactive', 'e' => array(
			array('TS', 'tcp', '14534', '14534'), array('TS', 'tcp', '51234', '51234'),
			array('TS', 'udp', '8767', '8768'))),
		'dns' => array('label' => 'DNS', 'def' => 'control', 'e' => array(
			array('DNS', 'tcp', '53', '53'), array('DNS', 'udp', '53', '53'))),
		'dot' => array('label' => 'DNS over TLS', 'x' => 1, 'def' => 'control', 'e' => array(array('DoT', 'tcp', '853', '853'))),
		'ntp' => array('label' => 'NTP', 'x' => 1, 'def' => 'control', 'e' => array(array('NTP', 'udp', '123', '123'))),
		'icmp' => array('label' => 'ICMP', 'def' => 'control', 'e' => array(array('ICMP', 'icmp', '', ''))),
		'http' => array('label' => 'HTTP/HTTPS', 'def' => '', 'e' => array(
			array('HTTP', 'tcp', '80', '80'), array('HTTPS', 'tcp', '443', '443'))),
		'quic' => array('label' => 'QUIC / HTTP3', 'x' => 1, 'def' => '', 'e' => array(array('QUIC', 'udp', '443', '443'))),
		'smtp' => array('label' => 'SMTP', 'def' => 'low', 'e' => array(array('SMTP', 'tcp', '25', '25'))),
		'pop3' => array('label' => 'POP3', 'def' => 'low', 'e' => array(array('POP3', 'tcp', '110', '110'))),
		'imap' => array('label' => 'IMAP', 'def' => 'low', 'e' => array(array('IMAP', 'tcp', '143', '143'))),
		'nntp' => array('label' => 'NNTP', 'def' => 'low', 'e' => array(
			array('NNTP', 'tcp', '119', '119'), array('NNTP', 'udp', '119', '119'))),
		'pptp' => array('label' => 'PPTP', 'def' => '', 'e' => array(
			array('PPTP', 'tcp', '1723', '1723'), array('PPTP-GRE', 'gre', '', ''))),
		'ipsec' => array('label' => 'IPsec', 'def' => '', 'e' => array(
			array('IPSEC', 'udp', '500', '500'), array('IPSEC-AH', 'ah', '', ''), array('IPSEC-ESP', 'esp', '', ''))),
		'streamingmp3' => array('label' => 'Streaming MP3 (Shoutcast)', 'def' => '', 'e' => array(array('MP3', 'tcp', '8000', '8100'))),
		'rtsp' => array('label' => 'RTSP', 'def' => '', 'e' => array(array('RTSP', 'tcp', '554', '554'))),
		'irc' => array('label' => 'IRC', 'def' => '', 'e' => array(array('IRC', 'tcp', '6667', '6670'))),
		'jabber' => array('label' => 'Jabber/XMPP', 'def' => '', 'e' => array(
			array('XMPP', 'tcp', '5222', '5223'), array('XMPP', 'tcp', '5269', '5269'))),
		'icq' => array('label' => 'ICQ', 'def' => '', 'e' => array(
			array('ICQ', 'tcp', '5190', '5190'), array('ICQ', 'udp', '5190', '5190'))),
		'aolinstantmessenger' => array('label' => 'AIM', 'def' => '', 'e' => array(array('AIM', 'tcp', '5190', '5190'))),
		'msnmessenger' => array('label' => 'MSN Messenger', 'def' => '', 'e' => array(
			array('MSN', 'tcp', '1863', '1863'), array('MSN', 'tcp', '6891', '6901'),
			array('MSN', 'udp', '6901', '6901'))),
		'lotusnotes' => array('label' => 'Lotus Notes', 'def' => '', 'e' => array(
			array('Notes', 'tcp', '1352', '1352'), array('Notes', 'udp', '1352', '1352'))),
		'smb' => array('label' => 'SMB/CIFS', 'def' => '', 'e' => array(
			array('SMB', 'tcp', '445', '445'), array('NetBIOS', 'tcp', '137', '139'))),
		'snmp' => array('label' => 'SNMP', 'def' => '', 'e' => array(
			array('SNMP', 'tcp', '161', '161'), array('SNMP', 'udp', '161', '161'))),
		'mysqlserver' => array('label' => 'MySQL', 'def' => '', 'e' => array(array('MySQL', 'tcp', '3306', '3306'))),
		'cvsup' => array('label' => 'CVSup', 'def' => '', 'e' => array(array('cvsup', 'tcp', '5999', '5999'))),
		'hbci' => array('label' => 'HBCI', 'def' => '', 'e' => array(array('HBCI', 'tcp', '3000', '3000'))),
		'slingbox' => array('label' => 'Slingbox', 'def' => '', 'e' => array(
			array('Slingbox', 'tcp', '5001', '5001'), array('Slingbox', 'udp', '5001', '5001'))),
	);
}

/* ------------------------------------------------------------------ */
/* Einstellungen                                                       */
/* ------------------------------------------------------------------ */

/* Queue-Laenge einer Klasse: eigener Wert, sonst bei CoDel SCG_QLIMIT_CODEL, sonst '' (pfSense-Standard 50) */
function scg_class_qlimit($cs) {
	$q = trim((string)($cs['qlimit'] ?? ''));
	if ($q !== '') {
		/* gespeicherte Werte aus aelteren Versionen ohne Obergrenze begrenzen */
		return ctype_digit($q) ? (string)max(1, min(SCG_QLIMIT_MAX, (int)$q)) : '';
	}
	return ($cs['aqm'] ?? 'codel') === 'codel' ? (string)SCG_QLIMIT_CODEL : '';
}

function scg_default_settings($scheme = 'simple') {
	$scheme = scg_scheme($scheme);
	$s = array(
		'scheme' => $scheme,
		'vlans' => array(),
		'classes' => array(),
		'voip' => array('enable' => false, 'provider' => 'Asterisk', 'address' => ''),
		'penalty' => '',
		'gameservers' => '',
		'games' => array(),
		'p2p' => array('bittorrent'),
		'others' => array(),
		'srcports' => false,
		'ecn' => false,
		'latprobe' => false,
		'latclass' => '',
		'inbound' => true,    /* Verbindungen aus dem Internet (Port-Weiterleitungen) shapen (Issue #19) */
		'aliasname' => 'SCG_LOCALNETS',
		'devudp' => true,
		'gamenets' => array(),
		'gamenets_extra' => '',
		'asn_url' => 'https://asn.ipinfo.app/api/text/list/AS%s',
		'localnets' => '10.0.0.0/8 172.16.0.0/12 192.168.0.0/16 169.254.0.0/16 224.0.0.0/4 fc00::/7 fe80::/10 ff00::/8',
		'mode' => 'single',   /* 'single' | 'gateway' (0.7.0, Queues pro Gateway) */
		'gw' => array(),      /* Gateway => array('down', 'up', 'cap', 'follow') */
		'templates' => array(), /* importierte Vorlagen: id => Vorlage (Issue #33) */
	);
	foreach (scg_classes($scheme) as $c => $d) {
		$s['classes'][$c] = array('weight' => $d['weight'], 'aqm' => 'codel', 'qlimit' => '');
	}
	foreach (scg_others_list() as $k => $d) {
		$s['others'][$k] = $d['def'] === '' ? '' : scg_role_class($scheme, $d['def']);
	}
	return $s;
}

function scg_load_settings() {
	$raw = scg_cfg_get(SCG_CFG, '');
	$saved = null;
	if (is_string($raw) && $raw !== '') {
		$saved = json_decode(base64_decode($raw), true);
	}
	/* Fallback: Sicherung in /conf (bleibt bei Paket-Neuinstallation erhalten) */
	if (!is_array($saved) && is_readable(SCG_BACKUP)) {
		$saved = json_decode(file_get_contents(SCG_BACKUP), true);
	}
	if (!is_array($saved)) {
		/* Neue Installation: 4-Klassen-Schema, Queues pro Gateway (issue #31) */
		$s = scg_default_settings('simple');
		$s['mode'] = 'gateway';
		if (function_exists('scg_gateways')) {
			$s['gw'] = scg_gw_prefill($s);
		}
		return $s;
	}
	/* Gespeicherte Einstellungen ohne Schema stammen aus Versionen vor 0.5 = klassisch */
	$scheme = scg_scheme($saved['scheme'] ?? 'classic');
	/* Migration: qACK heisst seit 0.5 qControl */
	if (isset($saved['classes']['qACK'])) {
		if (!isset($saved['classes']['qControl'])) {
			$saved['classes']['qControl'] = $saved['classes']['qACK'];
		}
		unset($saved['classes']['qACK']);
	}
	if (isset($saved['others']) && is_array($saved['others'])) {
		foreach ($saved['others'] as $k => $c) {
			if ($c === 'qACK') {
				$saved['others'][$k] = 'qControl';
			}
		}
	}
	$s = scg_default_settings($scheme);
	/* Vor 0.5.1 galt die Geraete-Adresse fuer den gesamten Verkehr */
	if (!isset($saved['devudp'])) {
		$s['devudp'] = false;
	}
	$valid = scg_classes($scheme);
	foreach ($saved as $k => $v) {
		if ($k == 'classes') {
			foreach ((array)$v as $c => $d) {
				if (isset($valid[$c]) && is_array($d)) {
					$s['classes'][$c] = array_merge($s['classes'][$c], $d);
				}
			}
		} elseif ($k == 'others') {
			foreach ((array)$v as $app => $c) {
				if (isset($s['others'][$app]) && ($c === '' || isset($valid[$c]))) {
					$s['others'][$app] = $c;
				}
			}
		} elseif ($k == 'voip') {
			$s[$k] = array_merge($s[$k], is_array($v) ? $v : array());
		} else {
			$s[$k] = $v;
		}
	}
	$s['scheme'] = $scheme;
	/* Klassen importierter Anwendungen (nicht in den Standardwerten) */
	foreach (scg_tpl_items($s, 'app') as $k => $d) {
		$c = $saved['others'][$k] ?? null;
		$s['others'][$k] = (is_string($c) && ($c === '' || isset($valid[$c]))) ? $c : scg_role_class($scheme, $d['role']);
	}
	return $s;
}

function scg_store_settings($s) {
	scg_cfg_set(SCG_CFG, base64_encode(json_encode($s)));
	@file_put_contents(SCG_BACKUP, json_encode($s));
}

/* Alias-Namen fuer die Autovervollstaendigung */
function scg_alias_names() {
	if (function_exists('get_alias_list')) {
		return array_values(get_alias_list(array("host", "network", "url", "urltable")));
	}
	$out = array();
	foreach ((array)scg_cfg_get('aliases/alias', array()) as $al) {
		if (is_array($al) && !empty($al['name']) && in_array($al['type'] ?? '', array('host', 'network', 'url', 'urltable'))) {
			$out[] = $al['name'];
		}
	}
	sort($out);
	return $out;
}

/* ------------------------------------------------------------------ */
/* Abfragen                                                            */
/* ------------------------------------------------------------------ */

/* LAN-artige Interfaces (ohne Gateway) */
function scg_local_interfaces() {
	$out = array();
	$list = get_configured_interface_with_descr();
	foreach ($list as $if => $descr) {
		if (function_exists('interface_has_gateway') && interface_has_gateway($if)) {
			continue;
		}
		$out[$if] = $descr;
	}
	return $out;
}

/* Vorhandene Limiter (Pipes) */
function scg_pipes() {
	$out = array();
	$pipes = scg_cfg_get('dnshaper/queue', array());
	if (!is_array($pipes)) {
		return $out;
	}
	foreach ($pipes as $i => $p) {
		if (!is_array($p) || empty($p['name'])) {
			continue;
		}
		$bw = '';
		if (isset($p['bandwidth']['item'][0]['bw'])) {
			$bw = $p['bandwidth']['item'][0]['bw'] . ' ' . ($p['bandwidth']['item'][0]['bwscale'] ?? '');
		}
		$sched = $p['sched'] ?? ($p['scheduler'] ?? '');
		$nq = (isset($p['queue']) && is_array($p['queue'])) ? count($p['queue']) : 0;
		$out[$p['name']] = array('idx' => $i, 'bw' => trim($bw), 'sched' => $sched, 'nq' => $nq);
	}
	return $out;
}

function scg_is_generated_queue($q) {
	return is_array($q) && isset($q['description']) && strpos($q['description'], SCG_QTAG) === 0;
}

function scg_is_generated_rule($r) {
	if (!is_array($r)) {
		return false;
	}
	if (isset($r['scg']) && $r['scg'] == 'yes') {
		return true;
	}
	return isset($r['descr']) && (strpos($r['descr'], SCG_RTAG) === 0 || strpos($r['descr'], SCG_RTAG2) === 0 ||
		strpos($r['descr'], SCG_RTAG3) === 0);
}

/* ------------------------------------------------------------------ */
/* Validierung                                                         */
/* ------------------------------------------------------------------ */

function scg_validate($s, &$errors) {
	$pipes = scg_pipes();
	$tags = array();
	$active = 0;
	$descr = function_exists('get_configured_interface_with_descr') ? (array)get_configured_interface_with_descr() : array();
	foreach ($s['vlans'] as $v) {
		if (empty($v['enable'])) {
			continue;
		}
		$active++;
		/* Meldungen mit dem Namen aus der GUI (z. B. CLIENTS), nicht opt1 */
		$v['if'] = $descr[$v['if']] ?? $v['if'];
		$t = $v['tag'] ?? '';
		if (!preg_match('/^[A-Za-z0-9]{1,10}$/', $t)) {
			$errors[] = scg_t('Tag for %s must be 1-10 characters [A-Za-z0-9].', $v['if']);
		} elseif (isset($tags[strtolower($t)])) {
			$errors[] = scg_t('Tag "%s" is used twice.', $t);
		}
		$tags[strtolower($t)] = true;
		$f = floatval($v['factor']);
		if ($f < 0.01 || $f > 1) {
			$errors[] = scg_t('Priority factor for %s must be between 0.01 and 1.', $v['if']);
		}
		/* Modus "gateway": Limiter haengen an den Gateways (scg_validate_gw) */
		if (scg_gw_mode($s)) {
			continue;
		}
		if (empty($v['down']) || !isset($pipes[$v['down']])) {
			$errors[] = scg_t('No valid download limiter selected for %s.', $v['if']);
		}
		if (empty($v['up']) || !isset($pipes[$v['up']])) {
			$errors[] = scg_t('No valid upload limiter selected for %s.', $v['if']);
		}
		if (!empty($v['down']) && $v['down'] === $v['up']) {
			$errors[] = scg_t('Download and upload limiter are identical for %s.', $v['if']);
		}
	}
	foreach ($s['classes'] as $c => $d) {
		$w = $d['weight'];
		if (!is_numeric($w) || intval($w) < 1 || intval($w) > 100) {
			$errors[] = scg_t('Weight of %s must be between 1 and 100.', $c);
		}
		if ($d['qlimit'] !== '' && (!ctype_digit((string)$d['qlimit']) || intval($d['qlimit']) < 1 || intval($d['qlimit']) > SCG_QLIMIT_MAX)) {
			$errors[] = scg_t('Queue length of %s must be empty or a number from 1 to %d.', $c, SCG_QLIMIT_MAX);
		}
		if (!in_array($d['aqm'], array('droptail', 'codel'))) {
			$errors[] = scg_t('Unknown AQM value for %s.', $c);
		}
	}
	foreach (array('voip' => $s['voip']['address'], 'penalty' => $s['penalty']) as $what => $a) {
		if ($a !== '' && !is_ipaddr($a) && !is_subnet($a) && !is_alias($a)) {
			$errors[] = scg_t('Address "%s" (%s) is not an IP, network or alias.', $a, $what);
		}
	}
	if (!empty($s['voip']['enable']) && $s['voip']['provider'] == 'Generic' && $s['voip']['address'] === '') {
		$errors[] = scg_t('VoIP "Generic" requires an address or alias.');
	}
	if (!preg_match('/^[A-Za-z0-9_]{1,31}$/', $s['aliasname'])) {
		$errors[] = scg_t('Alias name is invalid.');
	} else {
		foreach ((array)scg_cfg_get('aliases/alias', array()) as $al) {
			if (is_array($al) && ($al['name'] ?? '') === $s['aliasname'] && strpos($al['descr'] ?? '', SCG_QTAG) !== 0) {
				$errors[] = scg_t('An alias "%s" already exists and was not created by this package.', $s['aliasname']);
			}
		}
	}
	foreach (preg_split('/\s+/', trim((string)($s['gameservers'] ?? '')), -1, PREG_SPLIT_NO_EMPTY) as $t) {
		if (!is_ipaddr($t) && !is_subnet($t) && !is_alias($t) && !scg_is_hostname($t)) {
			$errors[] = scg_t('Game server "%s" is not an IP, network, host name or alias.', $t);
		}
	}
	foreach (preg_split('/[\s,;]+/', trim((string)($s['gamenets_extra'] ?? ''))) as $t) {
		if ($t !== '' && !preg_match('/^(?:AS)?\d{1,10}$/i', $t)) {
			$errors[] = scg_t('"%s" is not a valid AS number.', $t);
		}
	}
	if (scg_gamenet_asns($s) && (!preg_match('#^https://#', (string)$s['asn_url']) || substr_count((string)$s['asn_url'], '%s') != 1 || substr_count((string)$s['asn_url'], '%') != 1)) {
		$errors[] = scg_t('The ASN list URL must start with https:// and contain %%s exactly once.', '');
	}
	$nets = preg_split('/\s+/', trim($s['localnets']));
	if (empty($nets) || $nets[0] === '') {
		$errors[] = scg_t('The list of local networks must not be empty.');
	}
	foreach ($nets as $n) {
		if ($n !== '' && !is_subnet($n)) {
			$errors[] = scg_t('"%s" is not a valid network (CIDR).', $n);
		}
	}
	return $active;
}

/* ------------------------------------------------------------------ */
/* Plan erstellen                                                      */
/* ------------------------------------------------------------------ */

/*
 * IP-Version einer Regel mit fester Quelladresse: eine IPv4-Adresse oder ein
 * IPv4-Netz in einer inet6-Regel (oder umgekehrt) laesst pf den ganzen
 * Regelsatz ablehnen ("rule expands to no valid combination"). Aliase
 * (Tabellen) duerfen beide Versionen haben.
 */
function scg_addr_ipproto($a) {
	$ip = explode('/', trim((string)$a))[0];
	if (filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4) !== false) {
		return 'inet';
	}
	if (filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV6) !== false) {
		return 'inet6';
	}
	return 'inet46';
}

function scg_port($start, $end) {
	if ($start === '' || $start === null) {
		return '';
	}
	if ($end === '' || $end === null || $end == $start) {
		return (string)$start;
	}
	return "{$start}-{$end}";
}

/* Sammelt alle Match-Eintraege nach Klasse; tcp+udp mit gleichen Ports werden zusammengefasst */
function scg_collect_entries($s) {
	$sch = scg_scheme($s);
	$raw = array();
	foreach (array_keys(scg_classes($sch)) as $c) {
		$raw[$c] = array();
	}
	/* Klassisch (wie Wizard): Adresse ersetzt die Port-Liste. 4 Klassen: Geraete und Ports unabhaengig */
	if (!empty($s['voip']['enable']) && ($s['voip']['address'] === '' || $sch == 'simple')) {
		$vl = scg_voip_list();
		if (isset($vl[$s['voip']['provider']])) {
			foreach ($vl[$s['voip']['provider']]['e'] as $e) {
				$raw[scg_role_class($sch, 'voip')][] = $e;
			}
		}
	}
	/* importierte Vorlagen (Issue #33) mit eigener Rolle */
	$gl = scg_games_all($s);
	foreach ((array)$s['games'] as $k) {
		if (isset($gl[$k])) {
			$c = scg_role_class($sch, $gl[$k]['role'] ?? 'games');
			foreach ($gl[$k]['e'] as $e) {
				$e[0] = scg_short_label($gl[$k]['label']);
				$raw[$c][] = $e;
			}
		}
	}
	$pl = scg_p2p_all($s);
	foreach ((array)$s['p2p'] as $k) {
		if (isset($pl[$k])) {
			$c = scg_role_class($sch, $pl[$k]['role'] ?? 'p2p');
			foreach ($pl[$k]['e'] as $e) {
				$e[0] = scg_short_label($pl[$k]['label']);
				$raw[$c][] = $e;
			}
		}
	}
	$ol = scg_others_all($s);
	foreach ($ol as $k => $d) {
		$c = $s['others'][$k] ?? '';
		if ($c === '' || !isset($raw[$c])) {
			continue;
		}
		$lbl = scg_short_label($d['label']);
		foreach ($d['e'] as $e) {
			/* Unterscheidbare Teile (HTTP/HTTPS, ICMP6 ...) behalten */
			if (count($d['e']) == 1 || strpos($lbl, '/') === false) {
				$e[0] = $lbl;
			}
			$raw[$c][] = $e;
		}
	}

	$out = array();
	foreach ($raw as $c => $list) {
		$byport = array();
		foreach ($list as $e) {
			list($descr, $proto, $start, $end) = $e;
			$side = $e[4] ?? 'dst';
			$port = scg_port($start, $end);
			if ($proto == 'tcp' || $proto == 'udp') {
				$key = 'tu|' . $port . '|' . $side;
				if (isset($byport[$key])) {
					if ($byport[$key]['p'] != $proto && $byport[$key]['p'] != 'tcp/udp') {
						$byport[$key]['p'] = 'tcp/udp';
					}
					if (strpos($byport[$key]['d'], $descr) === false) {
						$byport[$key]['d'] .= '/' . $descr;
					}
					continue;
				}
				$byport[$key] = array('d' => $descr, 'p' => $proto, 'port' => $port, 'side' => $side);
			} else {
				$key = $proto . '|';
				if (!isset($byport[$key])) {
					$byport[$key] = array('d' => $descr, 'p' => $proto, 'port' => '', 'side' => 'dst');
				}
			}
		}
		$out[$c] = array_values($byport);
	}
	return $out;
}

/* Anzeigename ohne Zusaetze in Klammern, z. B. "Tiger Woods 2004 (PS2)" -> "Tiger Woods 2004" */
function scg_short_label($l) {
	return trim(preg_replace('/\s*\(.*\)\s*/', ' ', $l));
}

/* Hinweis in der Beschreibung generierter Aliase (Issue #32) */
define('SCG_ALIAS_HINT', 'do not delete, used by ShaperClassGen rules');
define('SCG_NOQUIC', 'SCG_P_NOQUIC');  /* Port-Alias: UDP ohne 443 */

/*
 * Port-Eintraege einer Klasse zu Port-Aliasen zusammenfassen (Issue #32):
 * statt einer Regel je Anwendung, Protokoll und Portbereich eine Regel je
 * Klasse, Protokoll und Seite (Ziel/Quelle). TCP und UDP mit gleicher
 * Portliste = eine Regel "tcp/udp". Ein einzelner Port braucht keinen Alias.
 * Liefert array('specs' => Klasse => Liste array(d, p, port, side),
 *               'aliases' => Name => array('type' => 'port', 'address', 'detail', 'descr')).
 */
function scg_port_alias_specs($s, $entries) {
	$out = array('specs' => array(), 'aliases' => array());
	foreach ($entries as $cls => $list) {
		$out['specs'][$cls] = array();
		$sets = array();  /* side => proto => port => labels */
		foreach ($list as $e) {
			if ($e['p'] == 'icmp' || $e['port'] === '' || !in_array($e['p'], array('tcp', 'udp', 'tcp/udp'), true)) {
				continue;
			}
			$side = $e['side'] ?? 'dst';
			$protos = $e['p'] == 'tcp/udp' ? array('tcp', 'udp') : array($e['p']);
			$sides = array();
			if ($side != 'src') {
				$sides[] = 'dst';
			}
			if ($side != 'dst' || !empty($s['srcports'])) {
				$sides[] = 'src';
			}
			foreach ($sides as $sd) {
				foreach ($protos as $pr) {
					foreach (explode('/', $e['d']) as $lbl) {
						$sets[$sd][$pr][$e['port']][$lbl] = true;
					}
				}
			}
		}
		foreach (array('dst', 'src') as $sd) {
			if (empty($sets[$sd])) {
				continue;
			}
			$tcp = $sets[$sd]['tcp'] ?? array();
			$udp = $sets[$sd]['udp'] ?? array();
			ksort($tcp, SORT_NATURAL);
			ksort($udp, SORT_NATURAL);
			if (array_map('strval', array_keys($tcp)) === array_map('strval', array_keys($udp))) {
				/* gleiche Ports: eine Regel tcp/udp (Schluessel sind teils Zahlen, daher kein array_merge) */
				foreach ($udp as $pt => $pl) {
					$tcp[$pt] += $pl;
				}
				$groups = array('tcp/udp' => $tcp);
			} else {
				$groups = array('tcp' => $tcp, 'udp' => $udp);
			}
			foreach ($groups as $pr => $ports) {
				if (!$ports) {
					continue;
				}
				$labels = array();
				foreach ($ports as $pl) {
					foreach (array_keys($pl) as $l) {
						$labels[$l] = true;
					}
				}
				$d = implode('/', array_keys($labels));
				$port = (string)array_keys($ports)[0];
				if (count($ports) > 1) {
					$an = 'SCG_P_' . $cls . '_' . ($pr == 'tcp/udp' ? 'TU' : strtoupper($pr)) . ($sd == 'src' ? '_SRC' : '');
					$det = array();
					foreach ($ports as $pl) {
						$det[] = substr(implode('/', array_keys($pl)), 0, 60);
					}
					$out['aliases'][$an] = array('type' => 'port',
						'address' => implode(' ', array_map(function ($x) { return str_replace('-', ':', $x); }, array_map('strval', array_keys($ports)))),
						'detail' => implode('||', $det),
						'descr' => SCG_QTAG . " Ports {$cls} " . strtoupper($pr) . ($sd == 'src' ? ' source' : '') . ' - ' . SCG_ALIAS_HINT);
					$port = $an;
				}
				$out['specs'][$cls][] = array('d' => $d . ($sd == 'src' ? ' src' : ''), 'p' => $pr, 'port' => $port, 'side' => $sd);
			}
		}
	}
	return $out;
}

function scg_qname($dir, $tag, $cls) {
	return ($dir == 'down' ? 'D_' : 'U_') . $tag . '_' . $cls;
}

/*
 * Beschreibung, die die gesetzten Limiter zeigt, da pfSense Pipes in der
 * Regeluebersicht nicht anzeigt. Format:
 *   SCG Pipe U/D_<Kuerzel>_<Klasse> <Anwendung>
 * In-Pipe = U_<Kuerzel>_<Klasse> (Upload), Out-Pipe = D_<Kuerzel>_<Klasse> (Download).
 * Gekuerzt wird nur der Anwendungsname, die Pipe bleibt immer vollstaendig.
 */
function scg_rule_descr($tag, $cls, $what) {
	$head = SCG_RTAG2 . "U/D_{$tag}_{$cls}";
	$room = SCG_DESCR_MAX - strlen($head) - 1;
	if ($room <= 0 || $what === '') {
		return substr($head, 0, SCG_DESCR_MAX);
	}
	return $head . ' ' . substr($what, 0, $room);
}

function scg_make_rule($v, $cls, $s, $descr, $proto = null, $ipproto = 'inet46', $port = '', $side = 'dst', $srcaddr = null, $dstaddr = null) {
	$r = array(
		'type' => 'match',
		'interface' => $v['if'],
		'ipprotocol' => $ipproto,
		'direction' => 'in',
		'floating' => 'yes',
		'statetype' => 'keep state',
		'source' => array(),
		'destination' => array('address' => $s['aliasname'], 'not' => ''),
		'descr' => scg_rule_descr($v['tag'], $cls, $descr),
		'dnpipe' => scg_qname('up', $v['tag'], $cls),
		'pdnpipe' => scg_qname('down', $v['tag'], $cls),
		'scg' => 'yes',
	);
	if (scg_gw_mode($s)) {
		/* Modus "gateway": nur markieren; die Gateway-Regeln (out) waehlen die Queues */
		unset($r['dnpipe'], $r['pdnpipe']);
		$r['tag'] = scg_pftag($v['tag'], $cls);
	}
	if ($dstaddr !== null && $dstaddr !== '') {
		$r['destination'] = array('address' => $dstaddr);
	}
	if ($srcaddr !== null && $srcaddr !== '') {
		$r['source']['address'] = $srcaddr;
	} else {
		$r['source']['any'] = '';
	}
	if ($proto !== null && $proto !== '') {
		$r['protocol'] = $proto;
		if ($proto == 'icmp') {
			$r['icmptype'] = 'any';
		}
	}
	if ($port !== '' && ($proto == 'tcp' || $proto == 'udp' || $proto == 'tcp/udp')) {
		if ($side == 'src') {
			$r['source']['port'] = $port;
		} else {
			$r['destination']['port'] = $port;
		}
	}
	return $r;
}

/*
 * Latenzmessung je Interface: Der Autorate-Dienst pingt fuer jedes geshapte
 * Interface mit einem eigenen DSCP-Wert. Eine Floating-Match-Regel auf den
 * WAN-Interfaces (Richtung out, Quelle = pfSense selbst) legt diese Pings in
 * die gewaehlte Queue des Interfaces (scg_latprobe_class); die Antworten
 * folgen dem State.
 * DSCP-Werte aus Pool 2 (xxxx11, RFC 2474: experimentell/lokal), damit sie
 * nicht mit ueblichen Markierungen kollidieren. Als TOS-Byte, ECN-Bits 0.
 */
/*
 * Klasse, durch die die Latenzmessung laeuft: gewaehlt oder die interaktive
 * Klasse des Schemas. Zeigt, was bevorzugter Verkehr unter Last erlebt.
 */
function scg_latprobe_class($s) {
	$c = (string)($s['latclass'] ?? '');
	if ($c !== '' && isset(scg_classes(scg_scheme($s))[$c])) {
		return $c;
	}
	return scg_role_class(scg_scheme($s), 'interactive');
}

function scg_latprobe_tos_pool() {
	$out = array();
	for ($dscp = 3; $dscp < 64; $dscp += 4) {
		$out[] = sprintf('0x%02x', $dscp << 2);
	}
	return $out;
}

/* Interfaces mit Gateway (WAN, VPN-Clients): dort verlassen die Pings die pfSense */
function scg_wan_interfaces() {
	$out = array();
	foreach (array_keys(get_configured_interface_with_descr()) as $if) {
		if (scg_if_is_wan($if)) {
			$out[] = $if;
		}
	}
	return $out;
}

function scg_latprobe_rule($v, $wanifs, $tos, $cls) {
	return array(
		'type' => 'match',
		'interface' => implode(',', $wanifs),
		'ipprotocol' => 'inet',
		'protocol' => 'icmp',
		'icmptype' => 'echoreq',
		'direction' => 'out',
		'floating' => 'yes',
		'statetype' => 'keep state',
		'source' => array('network' => '(self)'),
		'destination' => array('any' => ''),
		'dscp' => $tos,
		'descr' => scg_rule_descr($v['tag'], $cls, 'Latency probe'),
		/* Richtung out auf dem WAN = Upload; Antworten = Download */
		'dnpipe' => scg_qname('up', $v['tag'], $cls),
		'pdnpipe' => scg_qname('down', $v['tag'], $cls),
		'scg' => 'yes',
	);
}

/*
 * Verbindungen aus dem Internet (Issue #19): Port-Weiterleitungen und
 * eingehende Verbindungen kommen auf dem Gateway-Interface an und gehen
 * direkt zum Host; die Interface-Regeln (in, LAN-Seite) sehen sie nie. Die
 * Weiterleitung (rdr) wirkt vor den Filterregeln, die Regel sieht also schon
 * den Host als Ziel. Richtung in auf dem Gateway = Internet -> Host =
 * Download; Antworten des Hosts = Upload. Verbindungen von innen treffen auf
 * dem Gateway nur ihren bestehenden State, nie diese Regel.
 * $down/$up = Queue-Namen, $ifs = Gateway-Interfaces (kommagetrennt).
 */
function scg_inbound_rule($v, $ifs, $down, $up, $cls, $ipproto = 'inet46', $gwname = '') {
	$r = array(
		'type' => 'match',
		'interface' => implode(',', (array)$ifs),
		'ipprotocol' => $ipproto,
		'direction' => 'in',
		'floating' => 'yes',
		'statetype' => 'keep state',
		'source' => array('any' => ''),
		'destination' => array('network' => $v['if']),
		'descr' => scg_rule_descr($v['tag'], $cls, trim('Inbound ' . $gwname)),
		'dnpipe' => $down,
		'pdnpipe' => $up,
		'scg' => 'yes',
	);
	if ($gwname !== '') {
		$r['scg_gw'] = $gwname;
	}
	return $r;
}

/*
 * Messkanaele aus den tatsaechlich erzeugten Regeln (nicht aus den
 * gespeicherten Einstellungen): nur was angewendet ist, wird gemessen.
 * Liefert array(array('tag', 'if', 'tos' (int), 'class', 'gw', 'gws'), ...) in
 * Regelreihenfolge; 'gw'/'gws' nur im Modus "gateway" belegt (sonst '' / leer).
 */
function scg_latprobe_channels() {
	$ifs = array();
	$set = scg_load_settings();
	foreach ((array)($set['vlans'] ?? array()) as $v) {
		if (!empty($v['tag'])) {
			$ifs[$v['tag']] = $v['if'];
		}
	}
	$out = array();
	$seen = array();
	foreach ((array)scg_cfg_get('filter/rule', array()) as $r) {
		if (!scg_is_generated_rule($r) || empty($r['dscp']) || ($r['direction'] ?? '') !== 'out' || isset($r['disabled'])) {
			continue;
		}
		if (!preg_match('/^U\d*_([A-Za-z0-9]+)_(q[A-Za-z0-9]+)$/', (string)($r['dnpipe'] ?? ''), $m) ||
		    !preg_match('/^0x([0-9a-f]{2})$/i', (string)$r['dscp'], $t)) {
			continue;
		}
		$tos = hexdec($t[1]);
		if ($tos == 0) {
			continue;
		}
		/* Modus "gateway": dieselbe Probe (DSCP) auf jedem Gateway-Interface, ein Kanal je DSCP */
		/* mehrere Gateways je Regel (Issue #32): kommagetrennt */
		$gwl = array_values(array_filter(explode(',', (string)($r['scg_gw'] ?? '')), 'strlen'));
		if (isset($seen[$tos])) {
			foreach ($gwl as $gw) {
				if (!in_array($gw, $out[$seen[$tos]]['gws'], true)) {
					$out[$seen[$tos]]['gws'][] = $gw;
				}
			}
			continue;
		}
		$seen[$tos] = count($out);
		$out[] = array('tag' => $m[1], 'if' => $ifs[$m[1]] ?? '', 'tos' => $tos, 'class' => $m[2], 'gw' => '', 'gws' => $gwl);
	}
	/* 'gw': Standard-Gateway unter den Gateways mit Probe-Regel, sonst das erste; 'gws': alle */
	$def = null;
	foreach ($out as $i => $c) {
		if (!$c['gws']) {
			continue;
		}
		if ($def === null) {
			$def = array();
			foreach (scg_gateways() as $name => $g) {
				if (!empty($g['default'])) {
					$def[] = $name;
				}
			}
		}
		$hit = array_values(array_intersect($c['gws'], $def));
		$out[$i]['gw'] = $hit ? $hit[0] : $c['gws'][0];
	}
	return $out;
}

/*
 * $status: Gateway-Status (scg_gw_status) fuer 'follow'-Gateways im Modus
 * "gateway"; null = aktueller Status.
 */
function scg_build_plan($s, $status = null) {
	$plan = array('queues' => array(), 'rules' => array(), 'perif' => array(), 'aliases' => array(), 'probes' => array(), 'notes' => array(),
		'follow' => array());
	/* geloeschte Interfaces nie wieder erzeugen, auch nicht beim Nachziehen (issue #35) */
	$ifexist = scg_if_existing();
	$s['vlans'] = array_values(array_filter((array)($s['vlans'] ?? array()), function ($v) use ($ifexist) {
		return is_array($v) && isset($v['if'], $ifexist[$v['if']]);
	}));
	$sch = scg_scheme($s);
	$gwmode = scg_gw_mode($s);
	$pairs = $gwmode ? scg_gw_pairs($s) : array();
	$asns = scg_gamenet_asns($s);
	foreach ($asns as $n => $lbl) {
		$lbl = ($lbl === "AS{$n}") ? '' : $lbl;
		$asns[$n] = $lbl;
		$plan['aliases'][scg_gamenet_alias($n)] = array('url' => str_replace('%s', (string)$n, (string)$s['asn_url']), 'descr' => trim(SCG_QTAG . " Game network AS{$n} {$lbl}") . ' - ' . SCG_ALIAS_HINT);
	}
	list($gsdst, $gsentries) = scg_gameservers($s);
	if ($gsentries) {
		$plan['aliases']['SCG_GAMESERVERS'] = array('address' => implode(' ', $gsentries), 'descr' => SCG_QTAG . ' Game servers - ' . SCG_ALIAS_HINT);
	}
	/* UDP ohne Port 443 (QUIC-Downloads): ein Port-Alias mit zwei Bereichen */
	$entries = scg_collect_entries($s);
	$pa = scg_port_alias_specs($s, $entries);
	$plan['aliases'] += $pa['aliases'];
	$noquic = false;
	$ecn = !empty($s['ecn']) ? 'on' : '';
	foreach ($s['vlans'] as $v) {
		if (empty($v['enable'])) {
			continue;
		}
		$f = floatval($v['factor']);
		foreach (scg_classes($sch) as $cls => $d) {
			$cs = $s['classes'][$cls];
			$w = (int)round(intval($cs['weight']) * $f);
			$w = max(1, min(100, $w));
			/* Modus "gateway": dieselben Queues unter jedem Limiter-Paar (D<n>_/U<n>_) */
			$targets = $gwmode ? $pairs : array(0 => array('down' => $v['down'] ?? '', 'up' => $v['up'] ?? ''));
			foreach ($targets as $pn => $pair) {
				foreach (array('down', 'up') as $dir) {
					$plan['queues'][] = array(
						'pipe' => $pair[$dir],
						'name' => $gwmode ? scg_qname_gw($dir, $pn, $v['tag'], $cls) : scg_qname($dir, $v['tag'], $cls),
						'weight' => $w,
						'aqm' => $cs['aqm'],
						'qlimit' => scg_class_qlimit($cs),
						'ecn' => $ecn,
						'description' => SCG_QTAG . " {$v['tag']} {$cls} " . ($dir == 'down' ? 'Download' : 'Upload'),
					);
				}
			}
		}

		$rules = array();
		/* 1. Catch-all: aller Internetverkehr -> qDefault */
		$rules[] = scg_make_rule($v, 'qDefault', $s, 'Default');
		/* 2. Klassen, niedrigste zuerst (letzte passende Match-Regel gewinnt) */
		foreach (scg_rule_order($sch) as $cls) {
			if ($cls == scg_role_class($sch, 'voip') && ($sch == 'simple' || !empty($s['voip']['enable'])) && $s['voip']['address'] !== '') {
				$dl = ($sch == 'simple') ? 'Devices' : 'VoIP device';
				if (!empty($s['devudp'])) {
					/* Nur UDP ohne QUIC: Spiel-/Sprachverkehr ja, Downloads und Updates nein */
					$rules[] = scg_make_rule($v, $cls, $s, $dl . ' UDP', 'udp', scg_addr_ipproto($s['voip']['address']), SCG_NOQUIC, 'dst', $s['voip']['address']);
					$noquic = true;
				} else {
					$rules[] = scg_make_rule($v, $cls, $s, $dl, null, scg_addr_ipproto($s['voip']['address']), '', 'dst', $s['voip']['address']);
				}
			}
			foreach ($entries[$cls] as $e) {
				if ($e['p'] == 'icmp') {
					$rules[] = scg_make_rule($v, $cls, $s, $e['d'], 'icmp', 'inet');
					$rules[] = scg_make_rule($v, $cls, $s, $e['d'] . '6', 'icmp', 'inet6');
				} elseif ($e['port'] === '') {
					/* Protokoll ohne Port (z. B. GRE, ESP oder TCP gesamt) */
					$rules[] = scg_make_rule($v, $cls, $s, $e['d'], $e['p'], 'inet46', '', 'dst');
				}
			}
			/* Ports der Klasse: je Protokoll und Seite eine Regel (Port-Alias, Issue #32) */
			foreach ($pa['specs'][$cls] ?? array() as $e) {
				$rules[] = scg_make_rule($v, $cls, $s, $e['d'], $e['p'], 'inet46', $e['port'], $e['side']);
			}
			/* Netze der Spieleanbieter: UDP ohne QUIC */
			if ($cls == scg_role_class($sch, 'games')) {
				/* Eigene Spielserver: gesamter Verkehr (TCP und UDP), z. B. Minecraft Java */
				if ($gsdst !== null) {
					$rules[] = scg_make_rule($v, $cls, $s, 'Game servers', null, 'inet46', '', 'dst', null, $gsdst);
				}
				foreach ($asns as $n => $lbl) {
					$rules[] = scg_make_rule($v, $cls, $s, trim("AS{$n} {$lbl}"), 'udp', 'inet46', SCG_NOQUIC, 'dst', null, scg_gamenet_alias($n));
					$noquic = true;
				}
			}
		}
		/* 3. Strafbox zuletzt, damit sie immer gewinnt */
		if ($s['penalty'] !== '') {
			$rules[] = scg_make_rule($v, scg_role_class($sch, 'low'), $s, ($sch == 'simple') ? 'Devices' : 'Penalty box', null, scg_addr_ipproto($s['penalty']), '', 'dst', $s['penalty']);
		}
		$plan['perif'][$v['if']] = count($rules);
		$plan['rules'] = array_merge($plan['rules'], $rules);
	}
	if ($noquic) {
		$plan['aliases'][SCG_NOQUIC] = array('type' => 'port', 'address' => '1:442 444:65535', 'detail' => 'UDP below QUIC||UDP above QUIC',
			'descr' => SCG_QTAG . ' UDP ports except 443 (QUIC) - ' . SCG_ALIAS_HINT);
	}
	if ($gwmode) {
		scg_gw_plan($s, $plan, $status);
		return $plan;
	}
	/* 4. Verbindungen aus dem Internet (Port-Weiterleitungen): Standardklasse des Interfaces */
	if (!empty($s['inbound'])) {
		$wanifs = scg_wan_interfaces();
		foreach ($s['vlans'] as $v) {
			if (!empty($v['enable']) && $wanifs) {
				$plan['rules'][] = scg_inbound_rule($v, $wanifs, scg_qname('down', $v['tag'], 'qDefault'), scg_qname('up', $v['tag'], 'qDefault'), 'qDefault');
			}
		}
	}
	/* 5. Latenzmessung je Interface: eine Regel pro Interface am Ende des Blocks */
	if (!empty($s['latprobe'])) {
		$wanifs = scg_wan_interfaces();
		$pool = scg_latprobe_tos_pool();
		$lcls = scg_latprobe_class($s);
		$k = 0;
		foreach ($s['vlans'] as $v) {
			if (empty($v['enable'])) {
				continue;
			}
			if (!$wanifs) {
				$plan['notes'][] = scg_t('Latency per interface: no interface with a gateway found, no probe rules created.');
				break;
			}
			if ($k >= count($pool)) {
				$plan['notes'][] = scg_t('Latency per interface: only the first %d interfaces are measured.', count($pool));
				break;
			}
			$plan['probes'][$v['tag']] = $pool[$k];
			$plan['rules'][] = scg_latprobe_rule($v, $wanifs, $pool[$k++], $lcls);
		}
	}
	return $plan;
}

/* ------------------------------------------------------------------ */
/* Anwenden / Entfernen                                                */
/* ------------------------------------------------------------------ */

/* Entfernt generierte Queues/Regeln aus den uebergebenen Arrays */
function scg_strip(&$pipes, &$rules, &$oldnums) {
	foreach ($pipes as $pi => $pipe) {
		if (!is_array($pipe) || !isset($pipe['queue']) || !is_array($pipe['queue'])) {
			continue;
		}
		$keep = array();
		foreach ($pipe['queue'] as $q) {
			if (scg_is_generated_queue($q)) {
				$oldnums[$q['name']] = intval($q['number'] ?? 0);
			} else {
				$keep[] = $q;
			}
		}
		if (empty($keep)) {
			unset($pipes[$pi]['queue']);
		} else {
			$pipes[$pi]['queue'] = $keep;
		}
	}
	$keep = array();
	foreach ($rules as $r) {
		if (!scg_is_generated_rule($r)) {
			$keep[] = $r;
		}
	}
	$rules = $keep;
}

/*
 * Identity of a generated rule: the fields that define what it matches and
 * where it sends traffic. Fields pfSense adds or changes on its own (tracker,
 * created, updated, id, disabled ...) are left out.
 */
function scg_rule_identity($r) {
	$keys = array('type', 'interface', 'ipprotocol', 'protocol', 'icmptype', 'direction',
		'floating', 'source', 'destination', 'dscp', 'dnpipe', 'pdnpipe', 'tag', 'tagged', 'descr');
	$f = array();
	foreach ($keys as $k) {
		if (isset($r[$k])) {
			$f[$k] = scg_normalize_value($r[$k]);
		}
	}
	return md5(json_encode($f));
}

/* Arrays sorted by key and all scalars as strings, as read back from config.xml */
function scg_normalize_value($v) {
	if (is_array($v)) {
		ksort($v);
		foreach ($v as $k => $x) {
			$v[$k] = scg_normalize_value($x);
		}
		return $v;
	}
	return (string)$v;
}

/* Trackers of the currently generated rules, grouped by rule identity */
function scg_generated_rule_trackers($rules) {
	$out = array();
	foreach ($rules as $r) {
		if (!is_array($r) || !scg_is_generated_rule($r) || !isset($r['tracker']) || $r['tracker'] === '') {
			continue;
		}
		$out[scg_rule_identity($r)][] = array(
			'tracker' => (string)$r['tracker'],
			'created' => (isset($r['created']) && is_array($r['created'])) ? $r['created'] : null,
		);
	}
	return $out;
}

/* Anzahl generierter Floating-Regeln am Anfang der Floating-Liste */
function scg_leading_generated_floating($rules) {
	$n = 0;
	foreach ($rules as $r) {
		if (!is_array($r) || empty($r['floating'])) {
			continue;
		}
		if (!scg_is_generated_rule($r)) {
			break;
		}
		$n++;
	}
	return $n;
}

/*
 * pfSense speichert Trenner als Positionsnummer (frN) innerhalb der
 * Floating-Liste. Wenn der Generator-Block oben seine Groesse aendert,
 * werden die Trenner um die Differenz verschoben.
 */
function scg_adjust_separators($oldoff, $newoff) {
	if ($oldoff == $newoff) {
		return;
	}
	$seps = scg_cfg_get('filter/separator/floatingrules', null);
	if (!is_array($seps)) {
		return;
	}
	foreach ($seps as $k => $sep) {
		if (!is_array($sep) || !isset($sep['row'])) {
			continue;
		}
		$isarr = is_array($sep['row']);
		$row = $isarr ? ($sep['row'][0] ?? '') : $sep['row'];
		if (!preg_match('/^fr(\d+)$/', (string)$row, $m)) {
			continue;
		}
		$n = max(0, intval($m[1]) - $oldoff) + $newoff;
		$seps[$k]['row'] = $isarr ? array('fr' . $n) : 'fr' . $n;
	}
	scg_cfg_set('filter/separator/floatingrules', $seps);
}

/*
 * Bisheriger Versatz der Trenner. Erst ab 0.1.2 werden Trenner verschoben
 * (Merker 'sepshift'); aeltere Staende sind unverschoben -> 0.
 */
function scg_current_sep_offset($rules) {
	$prev = scg_load_settings();
	return !empty($prev['sepshift']) ? scg_leading_generated_floating($rules) : 0;
}

function scg_dummynet_names($pipes) {
	$names = array();
	$nums = array();
	foreach ($pipes as $p) {
		if (!is_array($p)) {
			continue;
		}
		$names[strtolower($p['name'] ?? '')] = true;
		if (isset($p['queue']) && is_array($p['queue'])) {
			foreach ($p['queue'] as $q) {
				$names[strtolower($q['name'] ?? '')] = true;
				if (isset($q['number'])) {
					$nums[intval($q['number'])] = true;
				}
			}
		}
	}
	return array($names, $nums);
}

/*
 * Nummern, die pfSense den Queues gibt (Issue #54): fortlaufend ueber alle
 * Limiter in der Reihenfolge der Konfiguration, ohne Ruecksicht auf das Feld
 * "number". Neue oder entfernte Queues verschieben also alle folgenden.
 */
function scg_dn_seq_numbers($pipes) {
	$out = array();
	$n = 1;
	foreach ((array)$pipes as $p) {
		if (!is_array($p) || empty($p['name'])) {
			continue;
		}
		foreach ((array)($p['queue'] ?? array()) as $q) {
			if (is_array($q) && !empty($q['name'])) {
				$out[$q['name']] = $n++;
			}
		}
	}
	return $out;
}

/* Queues, die es vorher und nachher gibt, deren Nummer sich aber aendert */
function scg_dn_renumbered($before, $after) {
	$out = array();
	foreach ($after as $name => $num) {
		if (isset($before[$name]) && $before[$name] !== $num) {
			$out[$name] = array($before[$name], $num);
		}
	}
	return $out;
}

/* Alle Firewall-States zuruecksetzen (wie Diagnostics > States > Reset States) */
function scg_reset_all_states() {
	if (function_exists('filter_flush_state_table')) {
		filter_flush_state_table();
	} else {
		mwexec(SCG_PFCTL . ' -F states', true);
	}
}

function scg_dnctl_delete($numbers) {
	foreach ($numbers as $n) {
		$n = intval($n);
		if ($n > 0) {
			mwexec("/sbin/dnctl queue delete " . escapeshellarg($n), true);
		}
	}
}

/* Prueft, ob fremde Regeln Queues referenzieren, die verschwinden */
function scg_dangling_refs($rules, $removed) {
	$warn = array();
	foreach ($rules as $r) {
		foreach (array('dnpipe', 'pdnpipe') as $k) {
			if (!empty($r[$k]) && isset($removed[$r[$k]])) {
				$warn[] = scg_t('Rule "%s" refers to the removed queue %s.', ($r['descr'] ?? '?'), $r[$k]);
			}
		}
	}
	return array_unique($warn);
}

/*
 * URL-Tabellen (Spieleanbieter-Netze) vorab laden. pfSense ueberspringt Regeln
 * mit leerem oder nicht ladbarem URL-Table-Alias und meldet das bei jedem
 * Filter-Reload. Solche ASNs bekommen deshalb keine Regeln, mit Hinweis.
 */
function scg_prefetch_urltables(&$plan, &$msgs) {
	if (!function_exists('process_alias_urltable')) {
		return;
	}
	foreach ($plan['aliases'] as $an => $ad) {
		if (!isset($ad['url'])) {
			continue;
		}
		process_alias_urltable($an, 'urltable', $ad['url'], 1, true);
		$n = 0;
		$f = "/var/db/aliastables/{$an}.txt";
		if (is_readable($f)) {
			foreach (file($f, FILE_IGNORE_NEW_LINES | FILE_SKIP_EMPTY_LINES) as $l) {
				$l = trim($l);
				if ($l !== '' && $l[0] !== '#' && (is_subnet($l) || is_ipaddr($l))) {
					$n++;
				}
			}
		}
		if ($n == 0) {
			unset($plan['aliases'][$an]);
			$plan['rules'] = array_values(array_filter($plan['rules'], function($r) use ($an) {
				return ($r['destination']['address'] ?? '') !== $an;
			}));
			$msgs[] = scg_t('The address list for %s (%s) is empty or could not be loaded. No rules were created for it.', $an, $ad['url']);
		}
	}
}

/*
 * Tracker-IDs fuer neue generierte Regeln: unveraenderte Regeln behalten
 * Tracker und Erstellzeit ($oldtrackers aus scg_generated_rule_trackers),
 * sonst eine neue, in $rules (bleibende Regeln) unbenutzte ID.
 */
function scg_assign_trackers($planrules, $rules, $oldtrackers) {
	/* Tracker-IDs eindeutig vergeben */
	$trackers = array();
	foreach ($rules as $r) {
		if (isset($r['tracker'])) {
			$trackers[$r['tracker']] = true;
		}
	}
	$t = (int)microtime(true);
	$now = time();
	$user = 'ShaperClassGen';
	if (isset($_SESSION['Username'])) {
		$user = $_SESSION['Username'] . '@ShaperClassGen';
	}
	/* trackers of the previous generated rules are never handed to a different rule */
	$retired = array();
	foreach ($oldtrackers as $list) {
		foreach ($list as $o) {
			$retired[$o['tracker']] = true;
		}
	}
	$new = array();
	foreach ($planrules as $r) {
		/*
		 * Unchanged rules keep their tracker and creation time, so tools that
		 * identify rules by tracker (rule statistics, Home Assistant switches)
		 * don't see a new rule on every apply.
		 */
		$id = scg_rule_identity($r);
		$old = null;
		while (!empty($oldtrackers[$id])) {
			$cand = array_shift($oldtrackers[$id]);
			if (!isset($trackers[$cand['tracker']])) {
				$old = $cand;
				break;
			}
		}
		if ($old !== null) {
			$trackers[$old['tracker']] = true;
			$r['tracker'] = $old['tracker'];
			$r['created'] = $old['created'] ?: array('time' => $now, 'username' => $user);
		} else {
			while (isset($trackers[$t]) || isset($retired[$t])) {
				$t++;
			}
			$trackers[$t] = true;
			$r['tracker'] = (string)$t;
			$r['created'] = array('time' => $now, 'username' => $user);
		}
		$new[] = $r;
	}
	return $new;
}

function scg_apply($s, &$errors, &$msgs) {
	$plan = scg_build_plan($s);
	if (empty($plan['queues'])) {
		$errors[] = (scg_gw_mode($s) && scg_gw_has_vlans($s))
			? scg_t('No gateway has limiters - nothing to generate.')
			: scg_t('No interface enabled - nothing to generate.');
		return false;
	}
	scg_prefetch_urltables($plan, $msgs);
	foreach ($plan['notes'] as $n) {
		$msgs[] = $n;
	}
	$pipes = scg_cfg_get('dnshaper/queue', array());
	$rules = scg_cfg_get('filter/rule', array());
	if (!is_array($pipes)) {
		$pipes = array();
	}
	if (!is_array($rules)) {
		$rules = array();
	}
	$oldoff = scg_current_sep_offset($rules);
	$oldtrackers = scg_generated_rule_trackers($rules);
	$seqbefore = scg_dn_seq_numbers($pipes);
	$oldnums = array();
	scg_strip($pipes, $rules, $oldnums);

	list($names, $usednums) = scg_dummynet_names($pipes);
	$pipeidx = array();
	$usedpipes = array();
	foreach ($plan['queues'] as $q) {
		$usedpipes[$q['pipe']] = true;
	}
	foreach ($pipes as $i => $p) {
		if (is_array($p) && isset($p['name'])) {
			$pipeidx[$p['name']] = $i;
		}
		/* Nur fuer Limiter warnen, die tatsaechlich verwendet werden */
		if (is_array($p) && isset($p['name'], $usedpipes[$p['name']]) && isset($p['sched']) &&
		    stripos($p['sched'], 'wf2q') === false && stripos($p['sched'], 'qfq') === false) {
			$msgs[] = scg_t('Note: limiter %s uses %s. Child queues need WF2Q+ (or QFQ), otherwise the weights have no effect.', $p['name'], $p['sched']);
		}
	}

	/* Nummern: bisherige Nummer je Name wiederverwenden, sonst naechste freie */
	foreach ($oldnums as $n => $num) {
		unset($usednums[$num]);
	}
	$reserved = array();
	foreach ($plan['queues'] as $q) {
		if (isset($oldnums[$q['name']]) && $oldnums[$q['name']] > 0 && !isset($usednums[$oldnums[$q['name']]])) {
			$reserved[$q['name']] = $oldnums[$q['name']];
			$usednums[$oldnums[$q['name']]] = true;
		}
	}
	$next = 1;
	foreach ($plan['queues'] as $q) {
		if (!isset($pipeidx[$q['pipe']])) {
			$errors[] = scg_t('Limiter %s does not exist.', $q['pipe']);
			return false;
		}
		if (isset($names[strtolower($q['name'])])) {
			$errors[] = scg_t('The name %s is already used by a limiter or queue.', $q['name']);
			return false;
		}
		$names[strtolower($q['name'])] = true;
		if (isset($reserved[$q['name']])) {
			$num = $reserved[$q['name']];
		} else {
			while (isset($usednums[$next])) {
				$next++;
			}
			$num = $next;
			$usednums[$num] = true;
		}
		$entry = array(
			'name' => $q['name'],
			'number' => (string)$num,
			'qlimit' => (string)$q['qlimit'],
			'weight' => (string)$q['weight'],
			'buckets' => '',
			'mask' => 'none',
			'maskbits' => '',
			'maskbitsv6' => '',
			'description' => $q['description'],
			'enabled' => 'on',
			'aqm' => $q['aqm'],
			'ecn' => $q['ecn'],
		);
		if ($q['aqm'] == 'codel') {
			$entry['param_codel_target'] = '5';
			$entry['param_codel_interval'] = '100';
		}
		$pi = $pipeidx[$q['pipe']];
		if (!isset($pipes[$pi]['queue']) || !is_array($pipes[$pi]['queue'])) {
			$pipes[$pi]['queue'] = array();
		}
		$pipes[$pi]['queue'][] = $entry;
	}

	$renumbered = scg_dn_renumbered($seqbefore, scg_dn_seq_numbers($pipes));

	$new = scg_assign_trackers($plan['rules'], $rules, $oldtrackers);
	/*
	 * Generierte Match-Regeln an den Anfang setzen, damit sie vor allen
	 * Quick-Regeln (pass/block) ausgewertet werden. Trenner werden mitgezogen.
	 */
	$rules = array_merge($new, $rules);

	/* Alias der lokalen Netze */
	$aliases = scg_cfg_get('aliases/alias', array());
	if (!is_array($aliases)) {
		$aliases = array();
	}
	$nets = preg_split('/\s+/', trim($s['localnets']));
	$alias = array(
		'name' => $s['aliasname'],
		'type' => 'network',
		'address' => implode(' ', $nets),
		'descr' => SCG_QTAG . ' Local networks (not shaped) - ' . SCG_ALIAS_HINT,
		'detail' => implode('||', array_fill(0, count($nets), 'lokal')),
	);
	$found = false;
	foreach ($aliases as $i => $al) {
		if (is_array($al) && ($al['name'] ?? '') === $s['aliasname']) {
			$aliases[$i] = $alias;
			$found = true;
		}
	}
	if (!$found) {
		$aliases[] = $alias;
	}
	/* Spieleanbieter-Netze als URL Table (IPs), taeglich aktualisiert; nicht mehr benoetigte eigene entfernen */
	foreach ($aliases as $i => $al) {
		if (is_array($al) && (strpos($al['name'] ?? '', 'SCG_AS') === 0 || strpos($al['name'] ?? '', 'SCG_P_') === 0 || ($al['name'] ?? '') === 'SCG_GAMESERVERS') &&
		    strpos($al['descr'] ?? '', SCG_QTAG) === 0 && !isset($plan['aliases'][$al['name']])) {
			unset($aliases[$i]);
		}
	}
	foreach ($plan['aliases'] as $an => $ad) {
		if (($ad['type'] ?? '') === 'port') {
			$entry = array('name' => $an, 'type' => 'port', 'address' => $ad['address'], 'descr' => $ad['descr'], 'detail' => $ad['detail']);
		} elseif (isset($ad['address'])) {
			$n = count(explode(' ', $ad['address']));
			$entry = array('name' => $an, 'type' => 'network', 'address' => $ad['address'], 'descr' => $ad['descr'],
				'detail' => implode('||', array_fill(0, $n, 'game server')));
		} else {
			$entry = array('name' => $an, 'type' => 'urltable', 'url' => $ad['url'], 'updatefreq' => '1',
				'address' => '', 'descr' => $ad['descr'], 'detail' => '');
		}
		$done = false;
		foreach ($aliases as $i => $al) {
			if (is_array($al) && ($al['name'] ?? '') === $an) {
				if (strpos($al['descr'] ?? '', SCG_QTAG) !== 0) {
					$errors[] = scg_t('An alias "%s" already exists and was not created by this package.', $an);
					return false;
				}
				$aliases[$i] = $entry;
				$done = true;
			}
		}
		if (!$done) {
			$aliases[] = $entry;
		}
	}

	$removed = array();
	foreach ($oldnums as $n => $num) {
		$removed[$n] = $num;
	}
	foreach ($plan['queues'] as $q) {
		unset($removed[$q['name']]);
	}
	foreach (scg_dangling_refs($rules, $removed) as $w) {
		$msgs[] = $w;
	}

	scg_cfg_set('dnshaper/queue', array_values($pipes));
	scg_cfg_set('filter/rule', array_values($rules));
	scg_cfg_set('aliases/alias', array_values($aliases));
	scg_adjust_separators($oldoff, count($new));
	$s['sepshift'] = true;
	scg_store_settings($s);
	scg_gw_follow_write(scg_gw_mode($s) ? $plan['follow'] : null);
	write_config("ShaperClassGen: " . count($plan['queues']) . " queues and " . count($new) . " rules generated");

	scg_dnctl_delete($removed);
	/* Synchron laden, damit die Queues danach geprueft werden koennen */
	$ferr = scg_filter_reload_sync();
	if ($ferr !== null) {
		/* Issue #50: pf hat den Regelsatz abgelehnt, die Firewall laeuft mit den alten Regeln */
		$errors[] = scg_t('pfSense could not load the new firewall rules, so the firewall keeps running the previous rules and the generated rules are not active. pfSense reports: %s', $ferr);
	}
	if (function_exists('clear_subsystem_dirty')) {
		clear_subsystem_dirty('shaper');
		clear_subsystem_dirty('filter');
		clear_subsystem_dirty('aliases');
	}
	$msgs[] = scg_t('%d queues and %d floating match rules created. Firewall is being reloaded.', count($plan['queues']), count($new));
	/* Geaenderte Queues verlieren im laufenden Betrieb ihr AQM (CoDel): Limiter neu anlegen */
	$rc = scg_dn_recreate();
	/* Dienst: Konfiguration, Limiter-Nummern und Probe-Kanaele sofort neu einlesen */
	scg_ar_signal();
	@file_put_contents(SCG_APPLIED, (string)time());
	if ($rc !== null && $rc[0] > 0) {
		$msgs[] = $rc[1] == 0
			? scg_t('CoDel re-activated on %d queues (limiters re-created).', $rc[0])
			: scg_t('CoDel is still not active on %d queues. See Status > Limiter Live.', $rc[1]);
	}
	if ($removed || $renumbered) {
		/* Bestehende Verbindungen behalten ihre alte Queue-Nummer (Issue #54) */
		$msgs[] = scg_t('%d queues were removed and %d queues got a new number. Existing connections keep their old queue number and may now run through the wrong queue until the firewall states are reset.', count($removed), count($renumbered));
		$GLOBALS['scg_state_reset_hint'] = true;
	}
	return true;
}

function scg_remove_all(&$msgs) {
	$pipes = scg_cfg_get('dnshaper/queue', array());
	$rules = scg_cfg_get('filter/rule', array());
	if (!is_array($pipes)) {
		$pipes = array();
	}
	if (!is_array($rules)) {
		$rules = array();
	}
	$before = count($rules);
	$oldoff = scg_current_sep_offset($rules);
	$oldtrackers = scg_generated_rule_trackers($rules);
	$oldnums = array();
	scg_strip($pipes, $rules, $oldnums);
	$nrules = $before - count($rules);
	foreach (scg_dangling_refs($rules, $oldnums) as $w) {
		$msgs[] = $w;
	}
	$aliases = scg_cfg_get('aliases/alias', array());
	$keep = array();
	$refs = array();
	foreach ($rules as $r) {
		foreach (array('source', 'destination') as $k) {
			if (isset($r[$k]['address'])) {
				$refs[$r[$k]['address']] = true;
			}
			if (isset($r[$k]['port'])) {
				$refs[$r[$k]['port']] = true;
			}
		}
	}
	foreach ((array)$aliases as $al) {
		/* Eigene Aliase entfernen, solange keine fremde Regel sie noch nutzt */
		if (is_array($al) && strpos($al['descr'] ?? '', SCG_QTAG) === 0 && !isset($refs[$al['name'] ?? ''])) {
			continue;
		}
		$keep[] = $al;
	}
	scg_cfg_set('dnshaper/queue', array_values($pipes));
	scg_cfg_set('filter/rule', array_values($rules));
	scg_cfg_set('aliases/alias', $keep);
	scg_adjust_separators($oldoff, 0);
	$st = scg_load_settings();
	$st['sepshift'] = true;
	scg_store_settings($st);
	scg_gw_follow_write(null);
	write_config("ShaperClassGen: generated objects removed");
	scg_dnctl_delete($oldnums);
	filter_configure();
	scg_ar_signal();
	$msgs[] = scg_t('%d queues and %d rules removed.', count($oldnums), $nrules);
	return true;
}

/* ------------------------------------------------------------------ */
/* Verwaiste Objekte geloeschter Interfaces/Gateways (issue #35)       */
/* ------------------------------------------------------------------ */

/* Alle in pfSense konfigurierten Interfaces (Schluessel wan, lan, optN) */
function scg_if_existing() {
	return function_exists('get_configured_interface_with_descr') ? (array)get_configured_interface_with_descr() : array();
}

/* Alle Gateway-Namen, auch deaktivierte (deaktiviert ist nicht geloescht) */
function scg_gw_existing() {
	$out = array();
	if (function_exists('return_gateways_array')) {
		foreach ((array)@return_gateways_array(true, false, true) as $name => $g) {
			$out[(string)(is_array($g) ? ($g['name'] ?? $name) : $name)] = true;
		}
	}
	foreach ((array)scg_cfg_get('gateways/gateway_item', array()) as $g) {
		if (is_array($g) && !empty($g['name'])) {
			$out[(string)$g['name']] = true;
		}
	}
	return $out;
}

/* Interface-Kuerzel (Tag) eines generierten Objekts aus Queue-/pf-Tag-Namen */
function scg_obj_tag($name) {
	if (preg_match('/^(?:[DU]\d*|SCG)_(.+)_(q[A-Za-z0-9]+)$/', (string)$name, $m)) {
		return $m[1];
	}
	return null;
}

function scg_rule_tag($r) {
	foreach (array('dnpipe', 'pdnpipe', 'tag', 'tagged') as $k) {
		if (!empty($r[$k]) && ($t = scg_obj_tag($r[$k])) !== null) {
			return $t;
		}
	}
	return null;
}

/*
 * Sucht generierte Regeln, Queues und Einstellungen, die zu geloeschten
 * Interfaces oder Gateways gehoeren. Liefert array('ifs' => Interface =>
 * Kuerzel, 'gws' => Gateway-Namen, 'rules' => Anzahl, 'queues' => Anzahl,
 * 'settings' => Anzahl Eintraege). Nur Objekte geloeschter Dinge zaehlen.
 */
function scg_orphans($s, $rules = null, $pipes = null) {
	$ifexist = scg_if_existing();
	$gwexist = scg_gw_existing();
	$res = array('ifs' => array(), 'gws' => array(), 'rules' => 0, 'queues' => 0, 'settings' => 0);
	$livetags = array();
	foreach ((array)($s['vlans'] ?? array()) as $v) {
		if (!is_array($v) || !isset($v['if'])) {
			continue;
		}
		if (isset($ifexist[$v['if']])) {
			$livetags[(string)($v['tag'] ?? '')] = true;
		} else {
			$res['ifs'][$v['if']] = (string)($v['tag'] ?? '');
			$res['settings']++;
		}
	}
	$deadtags = array();
	foreach ($res['ifs'] as $if => $tag) {
		if ($tag !== '' && !isset($livetags[$tag])) {
			$deadtags[$tag] = true;
		}
	}
	/* Limiter, die nur geloeschte Gateways nutzten */
	$liveplim = array();
	$deadlim = array();
	foreach ((array)($s['gw'] ?? array()) as $name => $c) {
		if (!is_array($c)) {
			continue;
		}
		$lims = array_filter(array((string)($c['down'] ?? ''), (string)($c['up'] ?? '')), 'strlen');
		if (isset($gwexist[$name])) {
			foreach ($lims as $l) {
				$liveplim[$l] = true;
			}
		} else {
			$res['gws'][] = (string)$name;
			$res['settings']++;
			foreach ($lims as $l) {
				$deadlim[$l] = true;
			}
		}
	}
	foreach ((array)($s['vlans'] ?? array()) as $v) {
		if (is_array($v) && isset($v['if'], $ifexist[$v['if']]) && !scg_gw_mode($s)) {
			foreach (array('down', 'up') as $d) {
				if (($v[$d] ?? '') !== '') {
					$liveplim[$v[$d]] = true;
				}
			}
		}
	}
	$deadlim = array_diff_key($deadlim, $liveplim);

	$rules = $rules ?? scg_cfg_get('filter/rule', array());
	foreach ((array)$rules as $r) {
		if (is_array($r) && scg_rule_orphaned($r, $ifexist, $gwexist, $deadtags)) {
			$res['rules']++;
		}
	}
	$pipes = $pipes ?? scg_cfg_get('dnshaper/queue', array());
	foreach ((array)$pipes as $p) {
		if (!is_array($p) || !is_array($p['queue'] ?? null)) {
			continue;
		}
		foreach ($p['queue'] as $q) {
			if (scg_is_generated_queue($q) && scg_queue_orphaned($q, (string)($p['name'] ?? ''), $deadtags, $deadlim)) {
				$res['queues']++;
			}
		}
	}
	$res['deadtags'] = array_keys($deadtags);
	$res['deadlim'] = array_keys($deadlim);
	return $res;
}

/* Generierte Regel eines geloeschten Interfaces/Gateways? (Teilweise betroffene zaehlen mit) */
function scg_rule_orphaned($r, $ifexist, $gwexist, $deadtags) {
	if (!scg_is_generated_rule($r)) {
		return false;
	}
	foreach (explode(',', (string)($r['interface'] ?? '')) as $if) {
		if ($if !== '' && !isset($ifexist[$if])) {
			return true;
		}
	}
	if (isset($r['destination']['network'])) {
		$net = preg_replace('/ip$/', '', (string)$r['destination']['network']);
		if (preg_match('/^(wan|lan|opt\d+)$/', $net) && !isset($ifexist[$net])) {
			return true;
		}
	}
	if (!empty($r['scg_gw'])) {
		foreach (explode(',', (string)$r['scg_gw']) as $g) {
			if ($g !== '' && $g !== SCG_GW_DEFAULT && !isset($gwexist[$g])) {
				return true;
			}
		}
	}
	$t = scg_rule_tag($r);
	return $t !== null && isset($deadtags[$t]);
}

function scg_queue_orphaned($q, $pipe, $deadtags, $deadlim) {
	$t = scg_obj_tag($q['name'] ?? '');
	return ($t !== null && isset($deadtags[$t])) || isset($deadlim[$pipe]);
}

/*
 * Entfernt verwaiste Objekte: Einstellungen geloeschter Interfaces/Gateways
 * werden gestrichen, danach wird mit den gespeicherten Einstellungen neu
 * erzeugt. Queue-Nummern und Tracker-IDs unveraenderter Regeln bleiben, nur
 * die verwaisten Objekte verschwinden (Paar-Nummern koennen nachruecken).
 */
function scg_remove_orphans(&$s, &$errors, &$msgs) {
	$o = scg_orphans($s);
	if ($o['rules'] + $o['queues'] + $o['settings'] == 0) {
		$msgs[] = scg_t('No orphaned objects found.');
		return true;
	}
	$vl = array();
	foreach ((array)$s['vlans'] as $v) {
		if (is_array($v) && isset($v['if']) && !isset($o['ifs'][$v['if']])) {
			$vl[] = $v;
		}
	}
	$s['vlans'] = $vl;
	foreach ($o['gws'] as $g) {
		unset($s['gw'][$g]);
	}
	/* Folger einer geloeschten Gruppe oder eines geloeschten Gateways: ungeshapt */
	$groups = scg_gateway_groups();
	$gwexist = scg_gw_existing();
	foreach ((array)($s['gw'] ?? array()) as $name => $c) {
		$f = is_array($c) ? (string)($c['follow'] ?? '') : '';
		if ($f !== '' && $f !== SCG_GW_DEFAULT && !isset($groups[$f]) && !isset($gwexist[$f])) {
			$s['gw'][$name] = array('down' => '', 'up' => '', 'cap' => false, 'follow' => '');
		}
	}
	$plan = scg_build_plan($s);
	if (empty($plan['queues'])) {
		/* nichts mehr zu erzeugen: alles Generierte entfernen */
		scg_store_settings($s);
		return scg_remove_all($msgs);
	}
	if (!scg_apply($s, $errors, $msgs)) {
		return false;
	}
	$msgs[] = scg_t('Orphaned objects removed (rules: %d, queues: %d, settings entries: %d).', $o['rules'], $o['queues'], $o['settings']);
	return true;
}

/* ------------------------------------------------------------------ */
/* Live-Status der Limiter (dnctl)                                     */
/* ------------------------------------------------------------------ */

/* Bandbreite aus "950.000 Mbit/s" in bit/s */
function scg_dn_bw($num, $unit) {
	$f = array('bit' => 1, 'Kbit' => 1000, 'Mbit' => 1000000, 'Gbit' => 1000000000);
	return (int)round(floatval($num) * ($f[$unit] ?? 1));
}

/*
 * Bucket-Zeile: "  0 ip  0.0.0.0/0  0.0.0.0/0  Tot_pkt Tot_bytes Pkt Byte Drp"
 * Die letzten fuenf Zahlen sind die Zaehler. Funktioniert auch fuer IPv6-Zeilen
 * und Masken mit mehreren Buckets.
 */
function scg_dn_bucket($line) {
	if (preg_match('/^\s*\d+\s+\S+\s.*\s(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s*$/', $line, $m)) {
		return array('pkts' => (float)$m[1], 'bytes' => (float)$m[2], 'drops' => (float)$m[5]);
	}
	return null;
}

/*
 * AQM-Zustand einer Queue aus dem Ende ihrer Zeile in "dnctl queue show"
 * (sbin/ipfw/dummynet.c, print_flowset_parms): " AQM CoDel ..." = aktiv,
 * "droptail" = kein AQM, leer = AQM-Flag gesetzt, aber im Kernel nicht
 * angehaengt ("flowset busy" beim Konfigurieren) -> laeuft als Tail Drop.
 * Bei RED folgt "RED w_q ..." in der naechsten Zeile.
 */
function scg_dn_aqm_state($line) {
	if (preg_match('/\bAQM\s+(?:type\s+)?([A-Za-z_]+)/', $line, $m)) {
		return strtolower($m[1]);
	}
	if (preg_match('/\bdroptail\s*$/', $line)) {
		return 'droptail';
	}
	return 'missing';
}

/* "dnctl queue show" -> Child-Queues mit summierten Zaehlern */
function scg_dn_parse_queues($lines) {
	$q = array();
	$cur = null;
	foreach ($lines as $l) {
		if (preg_match('/^q(\d+)\s+\d+\s+sl\.\s+(\d+)\s+flows.*?\bsched\s+(\d+)\s+weight\s+(\d+)/', $l, $m)) {
			$cur = intval($m[1]);
			$q[$cur] = array('flows' => intval($m[2]), 'sched' => intval($m[3]), 'weight' => intval($m[4]),
				'aqm' => scg_dn_aqm_state($l), 'pkts' => 0, 'bytes' => 0, 'drops' => 0);
			continue;
		}
		if ($cur !== null && $q[$cur]['aqm'] === 'missing' && preg_match('/^\s+G?\s?RED\s+w_q/', $l)) {
			$q[$cur]['aqm'] = 'red';
			continue;
		}
		if ($cur !== null && ($b = scg_dn_bucket($l)) !== null) {
			$q[$cur]['pkts'] += $b['pkts'];
			$q[$cur]['bytes'] += $b['bytes'];
			$q[$cur]['drops'] += $b['drops'];
		}
	}
	return $q;
}

/* "dnctl sched show" bzw. "dnctl pipe show" -> Limiter mit Bandbreite, Typ und Summen */
function scg_dn_parse_pipes($lines) {
	$p = array();
	$cur = null;
	foreach ($lines as $l) {
		if (preg_match('/^(\d{5}):\s+(?:([\d.]+)\s+(bit|Kbit|Mbit|Gbit)\/s|unlimited)/', $l, $m)) {
			$cur = intval($m[1]);
			$p[$cur] = array('bw' => isset($m[2]) && $m[2] !== '' ? scg_dn_bw($m[2], $m[3]) : 0,
				'type' => '', 'pkts' => 0, 'bytes' => 0, 'drops' => 0, 'lines' => 0);
			continue;
		}
		if ($cur === null) {
			continue;
		}
		if (preg_match('/\bsched\s+\d+\s+type\s+(\S+)/', $l, $m)) {
			$p[$cur]['type'] = $m[1];
			continue;
		}
		if (($b = scg_dn_bucket($l)) !== null) {
			$p[$cur]['pkts'] += $b['pkts'];
			$p[$cur]['bytes'] += $b['bytes'];
			$p[$cur]['drops'] += $b['drops'];
			$p[$cur]['lines']++;
		}
	}
	return $p;
}

/*
 * Zuordnung dummynet-Nummer -> Name.
 * pfSense vergibt die Nummern beim Laden neu (read_dummynet_config); die
 * Nummern in config.xml gelten nicht. Darum werden die Objekte von pfSense
 * selbst abgefragt. Fallback: gleiche Logik nachgebildet (Pipes in
 * Konfigurationsreihenfolge, Queues fortlaufend je Limiter).
 */
define('SCG_DN_NAMES_CACHE', '/var/run/scg_dn_names.json');

/*
 * scg_dn_names() mit Zwischenspeicher (Issue #16): read_dummynet_config()
 * kann auf ausgelasteten Systemen mehrere Sekunden dauern. Das Ergebnis
 * gilt, solange config.xml und die geladenen Limiter-Regeln unveraendert
 * sind. $stale_ok: einen veralteten Stand zurueckgeben statt neu zu
 * rechnen (Autorate-Gateway-Prozesse; der Elternprozess rechnet neu).
 */
function scg_dn_names($stale_ok = false) {
	global $g;
	$cfile = (isset($g['conf_path']) ? $g['conf_path'] : '/cf/conf') . '/config.xml';
	clearstatcache(true, $cfile);
	clearstatcache(true, SCG_DN_RULES);
	$key = (string)@filemtime($cfile) . '|' . (string)@filemtime(SCG_DN_RULES);
	$read = function () use ($key, $stale_ok) {
		$j = json_decode((string)@file_get_contents(SCG_DN_NAMES_CACHE), true);
		if (!is_array($j) || !isset($j['key'], $j['names']) || !is_array($j['names']) || count($j['names']) != 3) {
			return null;
		}
		if ($j['key'] !== $key && !$stale_ok) {
			return null;
		}
		/* JSON macht aus Zahlen-Schluesseln Strings: zurueck in Ganzzahlen */
		$out = array();
		foreach ($j['names'] as $i => $part) {
			$out[$i] = ($i < 2) ? array_combine(array_map('intval', array_keys((array)$part)), array_values((array)$part)) : array_map('intval', (array)$part);
		}
		return $out;
	};
	$r = $read();
	if ($r !== null) {
		return $r;
	}
	/* Nur ein Prozess rechnet; die anderen warten und lesen dann sein Ergebnis */
	$lk = @fopen(SCG_DN_NAMES_CACHE . '.lock', 'c');
	if ($lk) {
		@flock($lk, LOCK_EX);
		$r = $read();
		if ($r !== null) {
			@flock($lk, LOCK_UN);
			@fclose($lk);
			return $r;
		}
	}
	$r = scg_dn_names_uncached();
	$tmp = SCG_DN_NAMES_CACHE . '.' . getmypid() . '.tmp';
	if (@file_put_contents($tmp, json_encode(array('key' => $key, 'names' => $r))) !== false) {
		@rename($tmp, SCG_DN_NAMES_CACHE);
	}
	if ($lk) {
		@flock($lk, LOCK_UN);
		@fclose($lk);
	}
	return $r;
}

function scg_dn_names_uncached() {
	$pname = array();
	$qname = array();
	$porder = array();
	global $dummynet_pipe_list;
	if (function_exists('read_dummynet_config')) {
		try {
			read_dummynet_config();
			if (is_array($dummynet_pipe_list) && count($dummynet_pipe_list) > 0) {
				foreach ($dummynet_pipe_list as $pipe) {
					$pn = intval($pipe->GetNumber());
					$pname[$pn] = array('name' => $pipe->GetQname(), 'descr' => (string)$pipe->GetDescription());
					$porder[] = $pn;
					$i = 0;
					foreach ((array)$pipe->subqueues as $q) {
						$qname[intval($q->GetNumber())] = array('name' => $q->GetQname(),
							'descr' => (string)$q->GetDescription(), 'pipe' => $pn, 'order' => $i++);
					}
				}
				return array($pname, $qname, $porder);
			}
		} catch (Throwable $e) {
			$pname = $qname = $porder = array();
		}
	}
	$pnext = 1;
	$qnext = 1;
	foreach ((array)scg_cfg_get('dnshaper/queue', array()) as $pc) {
		if (!is_array($pc) || empty($pc['name'])) {
			continue;
		}
		$pn = isset($pc['number']) && $pc['number'] !== '' ? intval($pc['number']) : $pnext;
		$pnext = max($pnext, $pn) + 1;
		$pname[$pn] = array('name' => $pc['name'], 'descr' => $pc['description'] ?? '');
		$porder[] = $pn;
		$i = 0;
		foreach ((array)($pc['queue'] ?? array()) as $qc) {
			if (is_array($qc) && !empty($qc['name'])) {
				$qname[$qnext++] = array('name' => $qc['name'], 'descr' => $qc['description'] ?? '', 'pipe' => $pn, 'order' => $i++);
			}
		}
	}
	return array($pname, $qname, $porder);
}

/*
 * Limiter neu anlegen, deren Queues AQM (CoDel) verloren haben.
 *
 * Der Kernel lehnt AQM ab, sobald der Scheduler eines Limiters eine Instanz
 * hat, also sobald Verkehr durchlief ("config_aqm: flowset busy"). Bei jeder
 * Aenderung einer Queue im laufenden Betrieb faellt sie dadurch auf Tail Drop
 * zurueck. Abhilfe: betroffene Limiter samt Queues loeschen und die von
 * pfSense erzeugten Regeln (/tmp/rules.limiter) sofort neu laden; die Queues
 * haengen dann an einem frischen Scheduler. Laufende Bandbreiten (Autorate,
 * Speedtest-Drosselung) werden danach wiederhergestellt. Die Nummern bleiben
 * gleich, Firewall-States behalten ihre Queue.
 * Liefert array(betroffen vorher, betroffen nachher) oder null ohne Regeldatei.
 */
function scg_dn_recreate($rulesfile = SCG_DN_RULES) {
	$rules = @file_get_contents($rulesfile);
	if ($rules === false || trim($rules) === '') {
		return null;
	}
	$o = array();
	exec('/sbin/dnctl queue show 2>/dev/null', $o);
	$queues = scg_dn_parse_queues($o);
	$pipes = array();
	$before = 0;
	foreach ($queues as $q) {
		if ($q['aqm'] === 'missing') {
			$pipes[$q['sched']] = true;
			$before++;
		}
	}
	if (!$pipes) {
		return array(0, 0);
	}
	$o = array();
	exec('/sbin/dnctl pipe show 2>/dev/null', $o);
	$bw = array();
	foreach (scg_dn_parse_pipes($o) as $num => $p) {
		$bw[$num] = $p['bw'];
	}
	/* Queues zuerst laden: ohne Scheduler bekommen sie ihr AQM ohne "flowset busy"
	   und werden beim Anlegen des Schedulers angehaengt. Danach pipe/sched mit der
	   laufenden Bandbreite. Andere Limiter bleiben unberuehrt. */
	$qlines = array();
	$plines = array();
	foreach (preg_split('/\r?\n/', $rules) as $line) {
		$line = trim($line);
		if (preg_match('/^queue\s+\d+\s+config\s+pipe\s+(\d+)\b/', $line, $m) && isset($pipes[(int)$m[1]])) {
			$qlines[] = $line;
		} elseif (preg_match('/^(pipe|sched)\s+(\d+)\s+config\b/', $line, $m) && isset($pipes[(int)$m[2]])) {
			$pn = (int)$m[2];
			if ($m[1] === 'pipe' && !empty($bw[$pn])) {
				$kbit = max(1, (int)round($bw[$pn] / 1000));
				$line = preg_match('/\sbw\s+\S+/', $line) ? preg_replace('/\sbw\s+\S+/', " bw {$kbit}Kb", $line, 1) : $line . " bw {$kbit}Kb";
			}
			$plines[] = $line;
		}
	}
	if (!$plines) {
		return array($before, $before);
	}
	foreach ($queues as $qn => $q) {
		if (isset($pipes[$q['sched']])) {
			mwexec('/sbin/dnctl queue delete ' . intval($qn), true);
		}
	}
	foreach (array_keys($pipes) as $pn) {
		mwexec('/sbin/dnctl pipe delete ' . intval($pn), true);
	}
	/* own files in a root-only directory: fixed names in /tmp could be symlinks of another user */
	$qfile = tempnam('/var/run/', 'scg_dnq');
	$pfile = tempnam('/var/run/', 'scg_dnp');
	if ($qfile === false || $pfile === false) {
		return array($before, $before);
	}
	file_put_contents($qfile, implode("\n", $qlines) . "\n");
	file_put_contents($pfile, implode("\n", $plines) . "\n");
	if ($qlines) {
		mwexec('/sbin/dnctl ' . escapeshellarg($qfile), true);
	}
	mwexec('/sbin/dnctl ' . escapeshellarg($pfile), true);
	@unlink($qfile);
	@unlink($pfile);
	/* Neue Limiter: Autorate setzt seine Bandbreite neu, Probes bekommen neue States */
	scg_ar_signal();
	$o = array();
	exec('/sbin/dnctl queue show 2>/dev/null', $o);
	$after = 0;
	foreach (scg_dn_parse_queues($o) as $q) {
		if ($q['aqm'] === 'missing') {
			$after++;
		}
	}
	return array($before, $after);
}

/* Anzahl der Queues ohne angehaengtes AQM ("dnctl queue show") */
function scg_dn_aqm_missing() {
	$o = array();
	exec('/sbin/dnctl queue show 2>/dev/null', $o);
	$n = 0;
	foreach (scg_dn_parse_queues($o) as $q) {
		if ($q['aqm'] === 'missing') {
			$n++;
		}
	}
	return $n;
}

/*
 * Issue #52: CoDel automatisch reparieren. Laedt pfSense die Limiter unter Last
 * neu (z. B. Filter-Reload bei Gateway-Ereignissen), verlieren belegte Queues ihr
 * AQM ("flowset busy"). Der Dienst ruft das im Takt auf; geprueft wird alle 30 s.
 * Erst wenn zwei Pruefungen hintereinander Queues ohne AQM sehen und die
 * Limiter-Regeldatei seit 15 s unveraendert ist (Generate / Reload fertig), werden
 * die Limiter neu angelegt; hoechstens einmal je 10 min. Bleiben nach 3 Versuchen
 * in Folge Queues ohne AQM (Limiter direkt in einer Regel), wird aufgegeben, bis
 * alle Queues wieder AQM haben. $st = Zustand des Aufrufers (Referenz).
 * Liefert das Ergebnis von scg_dn_recreate() oder null, wenn nichts getan wurde.
 */
function scg_aqm_watch(&$st, $now, $missing = null, $recreate = 'scg_dn_recreate', $rulesfile = SCG_DN_RULES) {
	if (!is_array($st)) {
		$st = array();
	}
	$st += array('next' => 0, 'seen' => false, 'last' => 0, 'fails' => 0, 'gaveup' => false);
	if ($now < $st['next']) {
		return null;
	}
	$st['next'] = $now + 30;
	$n = ($missing === null) ? scg_dn_aqm_missing() : (int)$missing;
	if ($n === 0) {
		$st['seen'] = false;
		$st['fails'] = 0;
		$st['gaveup'] = false;
		return null;
	}
	clearstatcache(true, $rulesfile);
	$mt = @filemtime($rulesfile);
	if ($mt !== false && $mt > $now - 15) {
		return null;
	}
	if (!$st['seen']) {
		$st['seen'] = true;
		return null;
	}
	if ($st['gaveup'] || $now - $st['last'] < 600) {
		return null;
	}
	$st['last'] = $now;
	$rc = call_user_func($recreate);
	if ($rc === null) {
		return null;
	}
	if ($rc[1] > 0) {
		$st['fails']++;
		if ($st['fails'] >= 3) {
			$st['gaveup'] = true;
			syslog(LOG_WARNING, "ShaperClassGen: CoDel is still not active on {$rc[1]} queues after 3 repairs; a limiter is probably used directly by a rule, only a reboot helps");
			return $rc;
		}
	} else {
		$st['fails'] = 0;
		$st['seen'] = false;
	}
	syslog(LOG_NOTICE, "ShaperClassGen: CoDel was not active on {$rc[0]} queues (limiters reloaded under load); limiters re-created, {$rc[1]} queues still without CoDel");
	return $rc;
}

/* dummynet-Zaehler bleiben nur stabil, wenn leere Queues nicht geloescht werden */
function scg_dn_expire() {
	$v = trim((string)shell_exec('/sbin/sysctl -n net.inet.ip.dummynet.expire 2>/dev/null'));
	return $v === '' ? null : intval($v);
}

/* Setzt net.inet.ip.dummynet.expire=0 sofort und dauerhaft als System Tunable */
function scg_dn_fix_expire() {
	$items = scg_cfg_get('sysctl/item', array());
	if (!is_array($items)) {
		$items = array();
	}
	$found = false;
	foreach ($items as $i => $it) {
		if (is_array($it) && ($it['tunable'] ?? '') == 'net.inet.ip.dummynet.expire') {
			$items[$i]['value'] = '0';
			$found = true;
		}
	}
	if (!$found) {
		$items[] = array('tunable' => 'net.inet.ip.dummynet.expire', 'value' => '0',
			'descr' => 'Keep empty limiter queues (stable counters for Limiter Live)');
	}
	scg_cfg_set('sysctl/item', array_values($items));
	write_config("ShaperClassGen: net.inet.ip.dummynet.expire=0");
	mwexec("/sbin/sysctl net.inet.ip.dummynet.expire=0");
}

/*
 * Momentaufnahme aller Limiter und Queues mit Namen aus der Konfiguration.
 * $raw kann Testdaten enthalten (array('queue'=>..., 'sched'=>..., 'pipe'=>...)).
 */
function scg_dn_snapshot($raw = null) {
	if ($raw === null) {
		$raw = array();
		foreach (array('queue', 'sched', 'pipe') as $k) {
			$out = array();
			exec("/sbin/dnctl {$k} show 2>/dev/null", $out);
			$raw[$k] = $out;
		}
	}
	$queues = scg_dn_parse_queues($raw['queue']);
	$sched = scg_dn_parse_pipes($raw['sched']);
	$pipe = scg_dn_parse_pipes($raw['pipe']);

	/* Nummer -> Name, so wie pfSense die Limiter tatsaechlich geladen hat */
	list($pname, $qname, $porder) = scg_dn_names();

	$res = array('t' => microtime(true), 'pipes' => array());
	$nums = array_unique(array_merge($porder, array_keys($sched), array_keys($pipe)));
	foreach ($nums as $n) {
		$s = $sched[$n] ?? null;
		$pp = $pipe[$n] ?? null;
		/* Summen bevorzugt aus dem Scheduler, sonst aus der Pipe (FIFO/FQ ohne Child-Queues) */
		$src = ($s && $s['lines'] > 0) ? $s : (($pp && $pp['lines'] > 0) ? $pp : ($s ?: $pp));
		$res['pipes'][$n] = array(
			'num' => $n,
			'name' => $pname[$n]['name'] ?? "Pipe {$n}",
			'descr' => $pname[$n]['descr'] ?? '',
			'loaded' => ($s !== null || $pp !== null),
			'bw' => $s['bw'] ?? ($pp['bw'] ?? 0),
			'type' => $s['type'] ?? '',
			'pkts' => $src['pkts'] ?? 0,
			'bytes' => $src['bytes'] ?? 0,
			'drops' => $src['drops'] ?? 0,
			'queues' => array(),
		);
	}
	/* Queues den Limitern zuordnen, Reihenfolge wie in der Konfiguration */
	$qs = array();
	foreach ($queues as $qn => $q) {
		$meta = $qname[$qn] ?? array('name' => "Queue {$qn}", 'descr' => '', 'pipe' => $q['sched'], 'order' => 100000 + $qn);
		$pn = $q['sched'];
		$qs[$pn][] = array('num' => $qn, 'name' => $meta['name'], 'descr' => $meta['descr'], 'weight' => $q['weight'],
			'flows' => $q['flows'], 'aqm' => $q['aqm'], 'pkts' => $q['pkts'], 'bytes' => $q['bytes'], 'drops' => $q['drops'], 'order' => $meta['order']);
	}
	foreach ($qs as $pn => $list) {
		usort($list, function ($a, $b) { return $a['order'] <=> $b['order']; });
		if (!isset($res['pipes'][$pn])) {
			$res['pipes'][$pn] = array('num' => $pn, 'name' => "Pipe {$pn}", 'descr' => '', 'loaded' => true, 'bw' => 0,
				'type' => '', 'pkts' => 0, 'bytes' => 0, 'drops' => 0, 'queues' => array());
		}
		$res['pipes'][$pn]['queues'] = $list;
	}
	$res['pipes'] = array_values($res['pipes']);
	return $res;
}

/*
 * Hinweis zur richtigen Limiter-Bandbreite, je Anschlussart.
 * $open = true: aufgeklappt anzeigen.
 */
function scg_limiter_hint_html($open = false) {
	$row = function ($a, $b, $c, $d, $e) {
		return '<tr><td>' . $a . '</td><td>' . $b . '</td><td>' . $c . '</td><td>' . $d . '</td><td>' . $e . '</td></tr>';
	};
	return '<details' . ($open ? ' open' : '') . ' style="margin:8px 0">' .
	'<summary><b>' . scg_t('Which bandwidth belongs in the limiter?') . '</b></summary>' .
	'<p style="margin-top:6px">' . scg_t('The limiter must be <b>below</b> the actually usable rate, otherwise traffic queues at the provider and the weights have no effect. The nominal rate of the plan includes protocol overhead and is often not delivered constantly. Therefore enter the <b>reduced value</b> in the limiter; Autorate uses it as maximum and base.') . '</p>' .
	'<table class="table table-condensed" style="width:auto">' .
	'<thead><tr><th>' . scg_t('Connection') . '</th><th>' . scg_t('Reference') . '</th><th>' . scg_t('Download limiter') . '</th><th>' . scg_t('Upload limiter') . '</th><th>' . scg_t('Example') . '</th></tr></thead><tbody>' .
	$row(scg_t('Cable (DOCSIS / DVB-C)'), scg_t('Plan'), '80–85 %', '85–90 %', '1000/50 &rarr; 800/45') .
	$row('VDSL / Vectoring / Supervectoring', scg_t('Sync rate in the modem'), '90–93 %', '90 %', '250/40 &rarr; 230/36') .
	$row('ADSL / ADSL2+', scg_t('Sync rate in the modem'), '85–88 %', '85 %', '16/1 &rarr; 14/0.85') .
	$row(scg_t('Fiber (FTTH)'), scg_t('Plan'), '92–95 %', '92–95 %', '1000/500 &rarr; 930/470') .
	'</tbody></table>' .
	'<ul style="padding-left:18px">' .
	'<li>' . scg_t('<b>Cable:</b> The segment is shared with the neighbors and is often full in the evening; therefore keep more margin and enable Autorate.') . '</li>' .
	'<li>' . scg_t('<b>DSL:</b> The sync rate from the modem status is what counts, not the plan. ADSL has particularly high overhead because of ATM.') . '</li>' .
	'<li>' . scg_t('<b>Fine tuning:</b> Measure without shaping at a quiet time of day and set the limiter to about 90% of the measured value. Then check with downloads in two interfaces in Limiter Live: if the split matches the weights, the value is right; if both share about equally despite different weights, the limiter is still too high.') . '</li>' .
	'</ul><p class="help-block">' . scg_t('Guide values; they can differ depending on provider and line.') . '</p></details>';
}

/* ------------------------------------------------------------------ */
/* Interface-Zaehler                                                   */
/* ------------------------------------------------------------------ */

/* Bytes rein/raus eines realen Interfaces (z. B. igb0, igb1.20) */
function scg_if_bytes($real) {
	if ($real === '' || $real === null) {
		return null;
	}
	if (function_exists('pfSense_get_interface_stats')) {
		$x = @pfSense_get_interface_stats($real);
		if (is_array($x) && isset($x['inbytes'], $x['outbytes'])) {
			return array('in' => (float)$x['inbytes'], 'out' => (float)$x['outbytes']);
		}
	}
	/* Fallback: netstat; die letzten 8 Spalten sind
	 * Ipkts Ierrs Idrop Ibytes Opkts Oerrs Obytes Coll */
	$o = array();
	exec('/usr/bin/netstat -I ' . escapeshellarg($real) . ' -b -n 2>/dev/null', $o);
	foreach ($o as $l) {
		if (strpos($l, '<Link#') === false) {
			continue;
		}
		$t = preg_split('/\s+/', trim($l));
		$n = count($t);
		if ($n >= 9 && is_numeric($t[$n - 5]) && is_numeric($t[$n - 2])) {
			return array('in' => (float)$t[$n - 5], 'out' => (float)$t[$n - 2]);
		}
	}
	return null;
}

function scg_if_is_wan($if) {
	return (function_exists('interface_has_gateway') && interface_has_gateway($if)) ||
		(function_exists('interface_has_gatewayv6') && interface_has_gatewayv6($if)) ||
		in_array($if, scg_gwgroup_ifaces(), true);
}

/*
 * Interfaces, deren Gateways Mitglied einer Gateway-Gruppe sind (z. B. ein
 * LTE/5G-Ersatz-WAN, dessen Gateway nur unter System > Routing steht).
 * Gateways an internen Interfaces fuer statische Routen zaehlen nicht.
 */
function scg_gwgroup_ifaces() {
	$gwif = array();
	foreach ((array)scg_cfg_get('gateways/gateway_item', array()) as $g) {
		if (is_array($g) && !empty($g['name']) && !empty($g['interface'])) {
			$gwif[$g['name']] = $g['interface'];
		}
	}
	$out = array();
	foreach ((array)scg_cfg_get('gateways/gateway_group', array()) as $grp) {
		foreach ((array)($grp['item'] ?? array()) as $it) {
			$name = explode('|', (string)$it)[0];
			if (isset($gwif[$name])) {
				$out[$gwif[$name]] = true;
			}
		}
	}
	return array_keys($out);
}

/* Tunnel-Interfaces (VPN): ihr Verkehr laeuft zusaetzlich verschluesselt ueber das echte WAN */
function scg_if_is_tunnel($real) {
	return (bool)preg_match('/^(ovpn[cs]\d|wg\d|tun_wg|tun\d|tap\d|gif\d|gre\d|ipsec\d|enc\d|l2tp|vti)/', (string)$real);
}

/* 'wan' = physisches WAN, 'vpn' = Tunnel, 'lan' = internes Interface */
function scg_if_kind($if, $real) {
	if (scg_if_is_tunnel($real)) {
		return 'vpn';
	}
	return scg_if_is_wan($if) ? 'wan' : 'lan';
}

function scg_if_real($if) {
	return function_exists('get_real_interface') ? get_real_interface($if) : $if;
}

/* ------------------------------------------------------------------ */
/* Verbindungen (pf-States): ohne Queue verdaechtig, beenden, zuruecksetzen */
/* ------------------------------------------------------------------ */

/* Dauer "HH:MM:SS" (Stunden auch ueber 24) in Sekunden */
function scg_pf_dur($s) {
	$p = explode(':', $s);
	return count($p) == 3 ? intval($p[0]) * 3600 + intval($p[1]) * 60 + intval($p[2]) : 0;
}

/*
 * Ausgabe von "pfctl -vvss" in States zerlegen. Erste Zeile je State:
 *   <if> <proto> <links> [(<nat>)] <- | -> <rechts> [(<nat>)] <Zustand>
 * "<-" = State in Richtung in (links Ziel, rechts Quelle), "->" = out
 * (links Quelle, rechts Ziel). Klammer links bei out = urspruengliche
 * Quelle vor NAT, bei in = urspruengliches Ziel vor Port-Weiterleitung.
 * Liefert array(array('if','proto','dir','left','lnat','right','rnat','state',
 * 'age','bytes','id','rule'), ...).
 */
function scg_states_parse($lines) {
	$out = array();
	$cur = null;
	foreach ($lines as $l) {
		if (preg_match('/^(\S+) (\S+) (\S+)(?: \((\S+)\))? (<-|->) (\S+)(?: \((\S+)\))?\s+(\S+)\s*$/', $l, $m)) {
			if ($cur) {
				$out[] = $cur;
			}
			$cur = array('if' => $m[1], 'proto' => $m[2], 'dir' => $m[5] === '<-' ? 'in' : 'out', 'left' => $m[3], 'lnat' => $m[4],
				'right' => $m[6], 'rnat' => $m[7] ?? '', 'state' => $m[8], 'age' => 0, 'bytes' => 0, 'b0' => 0, 'b1' => 0, 'id' => '', 'rule' => '', 'rt' => '');
			continue;
		}
		if ($cur === null) {
			continue;
		}
		if (preg_match('/age (\d+:\d+:\d+).*?, ([\d]+):([\d]+) bytes/', $l, $m)) {
			$cur['age'] = scg_pf_dur($m[1]);
			/* b0 = in the direction the state was created (from its initiator), b1 = back */
			$cur['b0'] = (float)$m[2];
			$cur['b1'] = (float)$m[3];
			$cur['bytes'] = $cur['b0'] + $cur['b1'];
		} elseif (preg_match('/^\s*id: ([0-9a-f]+) creatorid: ([0-9a-f]+)/', $l, $m)) {
			$cur['id'] = $m[1] . '/' . $m[2];
			/* Policy-Routing: "route-to: <Gateway>@<Interface>" */
			if (preg_match('/route-to: \S*@(\S+)/', $l, $r)) {
				$cur['rt'] = $r[1];
			}
		} elseif (preg_match('/^\s*rule: .*?label "descr=([^"]*)"/', $l, $m)) {
			$cur['rule'] = $m[1];
		} elseif (preg_match('/^\s*rule: rdr /', $l)) {
			/* Port-Weiterleitung mit "Filter rule association: Pass" oder UPnP/PCP-Mapping: pf ueberspringt die Filterregeln */
			$cur['rdrpass'] = true;
			if (preg_match('/ label "([^"]*)"/', $l, $lm)) {
				$cur['rdrlabel'] = $lm[1];
			}
		}
	}
	if ($cur) {
		$out[] = $cur;
	}
	return $out;
}

/* Sind Inbound-Regeln (Issue #19) angewendet? */
function scg_is_applied_inbound() {
	foreach ((array)scg_cfg_get('filter/rule', array()) as $r) {
		if (is_array($r) && scg_is_generated_rule($r) && ($r['direction'] ?? '') === 'in' && isset($r['destination']['network']) &&
		    strpos((string)($r['descr'] ?? ''), ' Inbound') !== false && !isset($r['disabled'])) {
			return true;
		}
	}
	return false;
}

/* IPv4-/IPv6-Adresse eines Interfaces ('' wenn keine) */
function scg_if_ip($if) {
	return function_exists('get_interface_ip') ? (string)get_interface_ip($if) : '';
}

function scg_if_ip6($if) {
	return function_exists('get_interface_ipv6') ? (string)get_interface_ipv6($if) : '';
}

/* Port-Weiterleitungen mit "Filter rule association: Pass" (rdr pass): pf ueberspringt fuer sie alle Filterregeln */
function scg_rdr_pass_rules() {
	$out = array();
	foreach ((array)scg_cfg_get('nat/rule', array()) as $r) {
		if (is_array($r) && ($r['associated-rule-id'] ?? '') === 'pass' && !isset($r['disabled'])) {
			$port = (string)($r['destination']['port'] ?? '');
			$out[] = trim((string)($r['descr'] ?? '')) !== '' ? trim((string)$r['descr']) :
				strtoupper((string)($r['interface'] ?? '')) . ($port !== '' ? ' ' . $port : '') . ' -> ' . ($r['target'] ?? '');
		}
	}
	return $out;
}

/* Issue #53: UPnP IGD & PCP (miniupnpd) an? */
function scg_upnp_enabled() {
	return scg_cfg_get('installedpackages/miniupnpd/config/0/enable', '') === 'on';
}

/*
 * Labels der Weiterleitungen, die der UPnP-Dienst angelegt hat (Anchor "miniupnpd").
 * Seine rdr-Regeln ueberspringen wie "rdr pass" alle Filterregeln.
 */
function scg_upnp_rdr_labels($lines = null) {
	if ($lines === null) {
		$lines = array();
		exec(SCG_PFCTL . ' -a miniupnpd -sn 2>/dev/null', $lines);
	}
	$out = array();
	foreach ($lines as $l) {
		if (preg_match('/^rdr\b.* label "([^"]*)"/', $l, $m)) {
			$out[$m[1]] = true;
		}
	}
	return $out;
}

/* State einer UPnP/PCP/NAT-PMP-Weiterleitung? ($labels = scg_upnp_rdr_labels()) */
function scg_state_is_upnp($s, $labels) {
	if (empty($s['rdrpass']) || !isset($s['rdrlabel'])) {
		return false;
	}
	return isset($labels[$s['rdrlabel']]) || preg_match('/^(PCP MAP|NAT-PMP) /', $s['rdrlabel']);
}

/* Adresse ohne Port: "1.2.3.4:443" -> "1.2.3.4", "2001:db8::1[443]" -> "2001:db8::1" */
function scg_pf_host($a) {
	if (preg_match('/^(.*)\[\d+\]$/', $a, $m)) {
		return $m[1];
	}
	return preg_replace('/:\d+$/', '', $a);
}

/*
 * Verbindungen, die an den Limitern vorbei laufen koennen, nach Rate:
 *   old     - geshaptes Interface, State aelter als das letzte "Generate / Update"
 *             (vielleicht ohne oder mit veralteter Queue)
 *   portfwd - aus dem Internet gestartet (Port-Weiterleitung): nie geshapt
 *   self    - pfSense selbst (Quelle = WAN-Adresse, z. B. VPN-Tunnel)
 * Rate aus dem Byte-Unterschied zur letzten Abfrage. Liefert
 * array('t', 'applied', 'list' => array(...), 'total' => Anzahl States).
 */
/* Port of a pf address "1.2.3.4:443" / "[2001:db8::1]:443" / "2001:db8::1[443]" */
function scg_pf_port($a) {
	return preg_match('/[:\[](\d+)\]?$/', (string)$a, $m) ? (int)$m[1] : 0;
}

/*
 * Remote ports of pfSense's own VPN client tunnels ("udp|1194", "tcp|443"):
 * OpenVPN clients (server_port) and WireGuard peers (port). Their WAN states
 * carry the tunnel traffic (issue #18: VPN overhead).
 */
function scg_vpn_transport_ports() {
	$p = array();
	foreach ((array)scg_cfg_get('openvpn/openvpn-client', array()) as $c) {
		if (is_array($c) && empty($c['disable']) && ctype_digit((string)($c['server_port'] ?? ''))) {
			$proto = stripos((string)($c['protocol'] ?? 'UDP'), 'tcp') !== false ? 'tcp' : 'udp';
			$p[$proto . '|' . (int)$c['server_port']] = true;
		}
	}
	foreach ((array)scg_cfg_get('installedpackages/wireguard/peers/item', array()) as $c) {
		if (is_array($c) && ($c['enabled'] ?? 'yes') !== 'no' && ctype_digit((string)($c['port'] ?? ''))) {
			$p['udp|' . (int)$c['port']] = true;
		}
	}
	return $p;
}

/*
 * Issue #18: split "not shaped" (WAN total minus the limiters). $sums from
 * scg_conn_list(), $c = rates in bit/s over the same window: 'wan', 'lim',
 * 'vpn' (tunnel interfaces) as array(down, up), 'queues' => tag => array(down, up),
 * $shaped = real interface => tag. Returns array(down, up) per part and
 * 'bypass' per real interface.
 */
function scg_unshaped_breakdown($sums, $c, $shaped) {
	$z = array(0, 0);
	$sub = function ($a, $b) {
		return array(max(0, $a[0] - $b[0]), max(0, $a[1] - $b[1]));
	};
	$res = array('total' => $sub($c['wan'] ?? $z, $c['lim'] ?? $z), 'bypass' => array());
	$old = (array)($sums['old'] ?? array());
	$by = $z;
	foreach ((array)($sums['inet'] ?? array()) as $real => $r) {
		$tag = $shaped[$real] ?? null;
		if ($tag === null) {
			continue;
		}
		$b = $sub(array((float)$r[0], (float)$r[1]), $c['queues'][$tag] ?? $z);
		$res['bypass'][$real] = array('down' => $b[0], 'up' => $b[1], 'inet' => array((float)$r[0], (float)$r[1]),
			'old' => array_map('floatval', (array)($old[$real] ?? $z)));
		$by = array($by[0] + $b[0], $by[1] + $b[1]);
	}
	$res['bypass'] = (object)$res['bypass'];
	$res['queues'] = $by;
	$res['portfwd'] = array_map('floatval', (array)($sums['portfwd'] ?? $z));
	$res['vpnover'] = $sub((array)($sums['selfvpn'] ?? $z), $c['vpn'] ?? $z);
	$res['self'] = $sub((array)($sums['self'] ?? $z), (array)($sums['selfvpn'] ?? $z));
	$known = array(0, 0);
	foreach (array('queues', 'portfwd', 'vpnover', 'self') as $k) {
		$known = array($known[0] + $res[$k][0], $known[1] + $res[$k][1]);
	}
	$res['other'] = $sub($res['total'], $known);
	return $res;
}

/*
 * Byte counters for the breakdown (issue #18): WAN and VPN tunnel interfaces
 * array(in, out), limiters array(down, up) for the names in $down / $up,
 * queues per tag array(down, up) from the names [DU]<n>_<tag>_<class>.
 */
function scg_unshaped_counters($down, $up, $snap = null, $ifs = null) {
	$snap = $snap ?? scg_dn_snapshot();
	$ifs = $ifs ?? scg_if_counters();
	$c = array('wan' => array(0, 0), 'vpn' => array(0, 0), 'lim' => array(0, 0), 'queues' => array());
	foreach ($ifs as $i) {
		if (($i['kind'] ?? '') === 'wan' || ($i['kind'] ?? '') === 'vpn') {
			$k = $i['kind'];
			$c[$k] = array($c[$k][0] + (float)$i['in'], $c[$k][1] + (float)$i['out']);
		}
	}
	foreach ((array)($snap['pipes'] ?? array()) as $p) {
		if (isset($down[$p['name']])) {
			$c['lim'][0] += (float)$p['bytes'];
		} elseif (isset($up[$p['name']])) {
			$c['lim'][1] += (float)$p['bytes'];
		}
		foreach ((array)($p['queues'] ?? array()) as $q) {
			if (preg_match('/^([DU])\d*_([A-Za-z0-9]+)_/', (string)$q['name'], $m)) {
				$c['queues'][$m[2]] = $c['queues'][$m[2]] ?? array(0, 0);
				$c['queues'][$m[2]][$m[1] === 'D' ? 0 : 1] += (float)$q['bytes'];
			}
		}
	}
	return $c;
}

/* Rates (bit/s) between two scg_unshaped_counters() results */
function scg_unshaped_rates($a, $b, $dt) {
	$d = function ($x, $y) use ($dt) {
		return array(max(0, ((float)$y[0] - (float)$x[0]) * 8 / $dt), max(0, ((float)$y[1] - (float)$x[1]) * 8 / $dt));
	};
	$r = array('queues' => array());
	foreach (array('wan', 'vpn', 'lim') as $k) {
		$r[$k] = $d($a[$k] ?? array(0, 0), $b[$k] ?? array(0, 0));
	}
	foreach ((array)($b['queues'] ?? array()) as $tag => $v) {
		$r['queues'][$tag] = $d($a['queues'][$tag] ?? $v, $v);
	}
	return $r;
}

function scg_conn_list($lines = null, $now = null, $limit = 40) {
	$now = $now ?? microtime(true);
	if ($lines === null) {
		$lines = array();
		exec(SCG_PFCTL . ' -vvss 2>/dev/null', $lines);
	}
	$states = scg_states_parse($lines);
	$descr = get_configured_interface_with_descr();
	$wan = array();
	$wanip = array();
	$vpnreal = array();
	foreach (array_keys($descr) as $if) {
		$r = scg_if_real($if);
		if (scg_if_is_tunnel($r)) {
			$vpnreal[$r] = true;
		}
	}
	$vpnports = scg_vpn_transport_ports();
	foreach (scg_wan_interfaces() as $if) {
		$wan[scg_if_real($if)] = $if;
		foreach (array(scg_if_ip($if), scg_if_ip6($if)) as $ip) {
			if ($ip !== '') {
				$wanip[$ip] = scg_if_real($if);
			}
		}
	}
	/*
	 * Der WAN-State einer Port-Weiterleitung steht bei pfSense 2.9 auf "all"
	 * (nicht an das WAN gebunden): Interface ueber die Adresse vor der
	 * Weiterleitung bestimmen.
	 */
	foreach ($states as $i => $s) {
		if ($s['if'] === 'all' && $s['dir'] === 'in' && $s['lnat'] !== '' && isset($wanip[scg_pf_host($s['lnat'])])) {
			$states[$i]['if'] = $wanip[scg_pf_host($s['lnat'])];
		}
	}
	$shaped = array();
	$set = scg_load_settings();
	foreach ((array)($set['vlans'] ?? array()) as $v) {
		if (!empty($v['enable']) && !empty($v['if'])) {
			$shaped[scg_if_real($v['if'])] = $v['if'];
		}
	}
	$realdescr = array();
	foreach ($descr as $if => $d) {
		$realdescr[scg_if_real($if)] = $d;
	}
	$applied = (int)@file_get_contents(SCG_APPLIED);
	$prev = json_decode((string)@file_get_contents(SCG_CONNS_SNAP), true);
	$dt = is_array($prev) ? $now - ($prev['t'] ?? 0) : 0;
	$pb = (is_array($prev) && $dt > 0 && $dt < 120) ? ($prev['b'] ?? array()) : array();
	$pd = (is_array($prev) && $dt > 0 && $dt < 120) ? ($prev['d'] ?? array()) : array();
	/*
	 * Issue #18: rates by direction (bit/s) for the "not shaped" breakdown.
	 * inet = connections of shaped interfaces that leave through a WAN or VPN
	 * tunnel (no local traffic), old = those started before the last apply,
	 * portfwd, self = pfSense itself, selfvpn = of which VPN tunnel transport.
	 */
	$sums = array('ok' => !empty($pd), 'dt' => $dt, 'inet' => array(), 'old' => array(), 'portfwd' => array(0, 0), 'self' => array(0, 0), 'selfvpn' => array(0, 0));
	$egress = array();
	foreach ($states as $s) {
		if ($s['dir'] === 'out' && (isset($wan[$s['if']]) || isset($vpnreal[$s['if']]))) {
			$egress[($s['lnat'] !== '' ? $s['lnat'] : $s['left']) . '|' . $s['right']] = true;
		}
	}
	$drate = function ($s) use ($pd, $dt) {
		$p = $pd[$s['id']] ?? null;
		if (!is_array($p) || count($p) != 2 || $s['b0'] < $p[0] || $s['b1'] < $p[1]) {
			return null;
		}
		return array(($s['b0'] - $p[0]) * 8 / $dt, ($s['b1'] - $p[1]) * 8 / $dt);
	};
	$sadd = function (&$a, $r, $initiatorUp) {
		/* array(download, upload) */
		$a[0] = ($a[0] ?? 0) + ($initiatorUp ? $r[1] : $r[0]);
		$a[1] = ($a[1] ?? 0) + ($initiatorUp ? $r[0] : $r[1]);
	};
	$sd = array();
	/* Gegenstuecke: NAT-State am WAN zur LAN-Seite, Innen-State zur Port-Weiterleitung */
	$natpair = array();
	$inpair = array();
	$inpairif = array();
	foreach ($states as $s) {
		if (isset($wan[$s['if']]) && $s['dir'] === 'out' && $s['lnat'] !== '') {
			$natpair[$s['lnat'] . '|' . $s['right']] = $s['id'];
		} elseif (!isset($wan[$s['if']]) && $s['dir'] === 'out') {
			$inpair[$s['left'] . '|' . $s['right']] = $s['id'];
			$inpairif[$s['left'] . '|' . $s['right']] = $s['if'];
		}
	}
	/* Port-Weiterleitungen zu geshapten Interfaces sind geshapt, wenn die Inbound-Regeln (Issue #19) beim Start schon galten */
	$inbound = !empty($set['inbound']) && scg_is_applied_inbound();
	$upnpl = null;
	$snap = array();
	$list = array();
	/* Wohin geht der Verkehr der Interfaces? Rate je Interface und Gateway-Interface (route-to) */
	$routes = array();
	foreach ($states as $s) {
		if ($s['id'] === '') {
			continue;
		}
		$snap[$s['id']] = $s['bytes'];
		$sd[$s['id']] = array($s['b0'], $s['b1']);
		$r2 = $drate($s);
		if ($r2 !== null) {
			if (isset($shaped[$s['if']]) && $s['dir'] === 'in' && isset($egress[$s['right'] . '|' . $s['left']])) {
				$sadd($sums['inet'][$s['if']], $r2, true);
				if ($applied > 0 && $s['age'] > $now - $applied) {
					$sadd($sums['old'][$s['if']], $r2, true);
				}
			} elseif (isset($wan[$s['if']]) && $s['dir'] === 'out' && $s['lnat'] === '' && !in_array($s['proto'], array('icmp', 'icmp6', 'ipv6-icmp'), true)) {
				$sadd($sums['self'], $r2, true);
				if (isset($vpnports[$s['proto'] . '|' . scg_pf_port($s['right'])])) {
					$sadd($sums['selfvpn'], $r2, true);
				}
			}
		}
		if ($s['dir'] === 'in' && !isset($wan[$s['if']]) && isset($pb[$s['id']]) && $s['bytes'] > $pb[$s['id']]) {
			$via = $s['rt'] !== '' ? $s['rt'] : '';
			$routes[$s['if']][$via] = ($routes[$s['if']][$via] ?? 0) + ($s['bytes'] - $pb[$s['id']]) * 8 / $dt;
		}
		$grp = null;
		$client = $remote = '';
		$ids = array($s['id']);
		if (isset($shaped[$s['if']]) && $s['dir'] === 'in') {
			if ($applied > 0 && $s['age'] > $now - $applied) {
				$grp = 'old';
				$client = $s['right'];
				$remote = $s['left'];
				if (isset($natpair[$s['right'] . '|' . $s['left']])) {
					$ids[] = $natpair[$s['right'] . '|' . $s['left']];
				}
			}
		} elseif (isset($wan[$s['if']]) && $s['dir'] === 'in' && $s['lnat'] !== '') {
			$pk = $s['right'] . '|' . $s['left'];
			if ($inbound && empty($s['rdrpass']) && isset($inpairif[$pk], $shaped[$inpairif[$pk]]) && !($applied > 0 && $s['age'] > $now - $applied)) {
				continue;
			}
			$grp = 'portfwd';
			if ($r2 !== null) {
				$sadd($sums['portfwd'], $r2, false);
			}
			$client = $s['left'];
			$remote = $s['right'];
			if (isset($inpair[$s['right'] . '|' . $s['left']])) {
				$ids[] = $inpair[$s['right'] . '|' . $s['left']];
			}
		} elseif (isset($wan[$s['if']]) && $s['dir'] === 'out' && $s['lnat'] === '') {
			/* eigene Pings der pfSense (Autorate, Latenz-Proben, Gateway-Ueberwachung): kein Verkehr, nur Rauschen */
			if (in_array($s['proto'], array('icmp', 'icmp6', 'ipv6-icmp'), true)) {
				continue;
			}
			$grp = 'self';
			$client = $s['left'];
			$remote = $s['right'];
		}
		if ($grp === null) {
			continue;
		}
		$rate = isset($pb[$s['id']]) && $s['bytes'] >= $pb[$s['id']] ? ($s['bytes'] - $pb[$s['id']]) * 8 / $dt : null;
		$list[] = array('grp' => $grp, 'if' => $s['if'], 'ifdescr' => $realdescr[$s['if']] ?? $s['if'], 'proto' => $s['proto'],
			'client' => $client, 'remote' => $remote, 'age' => $s['age'], 'bytes' => $s['bytes'], 'rate' => $rate,
			'rule' => $s['rule'], 'rdrpass' => !empty($s['rdrpass']), 'upnp' => false, 'ids' => implode(',', $ids));
		if (!empty($s['rdrpass']) && $grp === 'portfwd') {
			if ($upnpl === null) {
				$upnpl = scg_upnp_rdr_labels();
			}
			$list[count($list) - 1]['upnp'] = scg_state_is_upnp($s, $upnpl);
		}
	}
	@file_put_contents(SCG_CONNS_SNAP, json_encode(array('t' => $now, 'b' => $snap, 'd' => $sd)));
	usort($list, function ($a, $b) {
		$ra = $a['rate'] ?? -1;
		$rb = $b['rate'] ?? -1;
		return ($rb <=> $ra) ?: ($b['bytes'] <=> $a['bytes']);
	});
	/* Je Interface: array(array(Gateway-Interface, Bezeichnung, Rate), ...), nach Rate; '' = Standardroute */
	$rout = array();
	foreach ($routes as $if => $vias) {
		arsort($vias);
		foreach ($vias as $via => $rate) {
			$rout[$if][] = array($via, $via === '' ? '' : ($realdescr[$via] ?? $via), round($rate));
		}
	}
	$sums['inet'] = (object)$sums['inet'];
	$sums['old'] = (object)$sums['old'];
	return array('t' => $now, 'applied' => $applied, 'total' => count($states), 'list' => array_slice($list, 0, $limit), 'routes' => (object)$rout, 'sums' => $sums);
}

/* States anhand ihrer IDs ("id/creatorid", kommagetrennt) beenden; liefert die Anzahl */
function scg_conn_kill($ids) {
	$n = 0;
	foreach (explode(',', (string)$ids) as $id) {
		$id = trim($id);
		if (!preg_match('/^[0-9a-f]{1,16}\/[0-9a-f]{1,8}$/', $id)) {
			continue;
		}
		exec(SCG_PFCTL . ' -k id -k ' . escapeshellarg($id) . ' 2>&1', $o, $rc);
		$n += ($rc == 0) ? 1 : 0;
	}
	return $n;
}

/*
 * Alle Verbindungen eines (nicht-WAN-)Interfaces beenden: States des
 * Interfaces leeren und die zugehoerigen NAT-States am WAN ebenfalls.
 * Liefert die Anzahl beendeter States oder null bei ungueltigem Interface.
 */
function scg_if_reset_states($if, $lines = null) {
	$descr = get_configured_interface_with_descr();
	if (!isset($descr[$if])) {
		return null;
	}
	$real = scg_if_real($if);
	if ($real === '' || !preg_match('/^[A-Za-z0-9_.]+$/', $real)) {
		return null;
	}
	/* VPN-Tunnel (Issue #23) ja, physische WANs nie (das wuerde auch die Tunnel trennen) */
	$tunnel = scg_if_is_tunnel($real);
	if (!$tunnel && scg_if_is_wan($if)) {
		return null;
	}
	if ($lines === null) {
		$lines = array();
		exec(SCG_PFCTL . ' -vvss 2>/dev/null', $lines);
	}
	$states = scg_states_parse($lines);
	if ($tunnel) {
		return scg_tunnel_reset_states($real, $states);
	}
	$wan = array();
	foreach (scg_wan_interfaces() as $w) {
		$wan[scg_if_real($w)] = true;
	}
	$natpair = array();
	foreach ($states as $s) {
		if (isset($wan[$s['if']]) && $s['dir'] === 'out' && $s['lnat'] !== '') {
			$natpair[$s['lnat'] . '|' . $s['right']] = $s['id'];
		}
	}
	$pairs = array();
	$n = 0;
	foreach ($states as $s) {
		if ($s['if'] !== $real) {
			continue;
		}
		$n++;
		if ($s['dir'] === 'in' && isset($natpair[$s['right'] . '|' . $s['left']])) {
			$pairs[] = $natpair[$s['right'] . '|' . $s['left']];
		}
	}
	exec(SCG_PFCTL . ' -i ' . escapeshellarg($real) . ' -Fs 2>&1');
	return $n + scg_conn_kill(implode(',', $pairs));
}

/*
 * VPN-Tunnel zuruecksetzen (Issue #23): alle States des Tunnel-Interfaces
 * leeren und die zugehoerigen States auf der Innenseite (LAN/VLAN, Richtung
 * in) beenden, damit die Verbindungen neu ueber die aktuellen Queues und
 * Leitungen aufgebaut werden. Gegenstueck eines ausgehenden Tunnel-States
 * (mit NAT: Originalquelle in Klammern) ist der innere State mit derselben
 * Quelle und demselben Ziel. Der Transport des Tunnels selbst (OpenVPN/
 * WireGuard per UDP) liegt am physischen WAN und bleibt unberuehrt.
 */
function scg_tunnel_reset_states($real, $states) {
	$inside = array();
	foreach ($states as $s) {
		if ($s['dir'] === 'in' && $s['if'] !== $real && !scg_if_is_tunnel($s['if'])) {
			$inside[$s['right'] . '|' . $s['left']] = $s['id'];
		}
	}
	$pairs = array();
	$n = 0;
	foreach ($states as $s) {
		if ($s['if'] !== $real) {
			continue;
		}
		$n++;
		if ($s['dir'] === 'out') {
			$src = $s['lnat'] !== '' ? $s['lnat'] : $s['left'];
			$k = $src . '|' . $s['right'];
			if (isset($inside[$k]) && $inside[$k] !== '') {
				$pairs[] = $inside[$k];
			}
		}
	}
	exec(SCG_PFCTL . ' -i ' . escapeshellarg($real) . ' -Fs 2>&1');
	return $n + scg_conn_kill(implode(',', $pairs));
}

/* Zaehler aller zugewiesenen Interfaces */
function scg_if_counters() {
	$out = array();
	/* FreeBSD zaehlt den Verkehr eines VLANs auch am Eltern-Interface mit: VLAN-Zaehler dort abziehen */
	$children = array();
	foreach ((array)scg_cfg_get('vlans/vlan', array()) as $v) {
		if (is_array($v) && !empty($v['if']) && !empty($v['vlanif'])) {
			$children[$v['if']][] = $v['vlanif'];
		}
	}
	foreach (get_configured_interface_with_descr() as $if => $descr) {
		$real = scg_if_real($if);
		$st = scg_if_bytes($real);
		if ($st === null) {
			continue;
		}
		foreach ($children[$real] ?? array() as $c) {
			$cs = scg_if_bytes($c);
			if ($cs !== null) {
				$st['in'] = max(0, $st['in'] - $cs['in']);
				$st['out'] = max(0, $st['out'] - $cs['out']);
			}
		}
		$kind = scg_if_kind($if, $real);
		$out[] = array('if' => $if, 'descr' => $descr, 'real' => $real, 'in' => $st['in'], 'out' => $st['out'],
			'kind' => $kind, 'wan' => ($kind === 'wan'));
	}
	return $out;
}

/* Nach Installation: Autorate-Dienst starten, falls aktiviert */
function shaperclassgen_install() {
	@chmod('/usr/local/etc/rc.d/scg_autorate.sh', 0755);
	mwexec_bg('/bin/sh /usr/local/etc/rc.d/scg_autorate.sh start >/dev/null 2>&1 </dev/null');
	/* Speedtest-Zeitplan wiederherstellen */
	if (file_exists('/usr/local/pkg/shaperclassgen_speedtest.inc')) {
		require_once('/usr/local/pkg/shaperclassgen_speedtest.inc');
		scg_st_install_cron(scg_st_settings());
	}
	return true;
}

/*
 * Wird bei Deinstallation aufgerufen. Autorate wird gestoppt und die
 * Limiter-Bandbreiten wiederhergestellt; erzeugte Queues/Regeln bleiben.
 */
function shaperclassgen_deinstall() {
	if (file_exists('/usr/local/etc/rc.d/scg_autorate.sh')) {
		mwexec('/bin/sh /usr/local/etc/rc.d/scg_autorate.sh stop >/dev/null 2>&1 </dev/null');
	}
	/* Speedtest-Zeitplan entfernen; Messwerte in /var/db bleiben erhalten */
	if (!function_exists('install_cron_job')) {
		require_once('services.inc');
	}
	if (function_exists('install_cron_job')) {
		install_cron_job('/usr/local/bin/php -f /usr/local/pkg/shaperclassgen_speedtest.php run', false);
	}
	@unlink('/var/tmp/scg_speedtest.bin');
	@unlink('/var/db/scg_speedtest.bin');
	return true;
}

/* ------------------------------------------------------------------ */
/* Queues pro Gateway (0.7.0): Grundlagen                              */
/* ------------------------------------------------------------------ */
/*
 * Einstellungen (siehe docs/design-0.7.0.md):
 *   'mode' => 'single' (wie bisher: Limiter je Interface in vlans[].down/up)
 *           | 'gateway' (Klassen per pf-Tag, Queues je Gateway)
 *   'gw'   => Gateway-Name => array(
 *               'down' => Limitername | '',  'up' => Limitername | '',
 *               'cap'  => bool (begrenztes Datenvolumen),
 *               'follow' => '' | Name einer Gateway-Gruppe (nur VPN: Tunnel
 *                           laeuft ueber diese Gruppe, nimmt die Limiter des
 *                           gerade aktiven Mitglieds))
 */

/* Gateways aus System > Routing: Name => array(name, if, real, descr, ipproto, kind wan|vpn, default) */
function scg_gateways() {
	$list = array();
	if (function_exists('return_gateways_array')) {
		$list = (array)@return_gateways_array(false, false, true);
	} else {
		foreach ((array)scg_cfg_get('gateways/gateway_item', array()) as $g) {
			if (is_array($g) && !empty($g['name'])) {
				$list[$g['name']] = $g;
			}
		}
	}
	$descr = function_exists('get_configured_interface_with_descr') ? get_configured_interface_with_descr() : array();
	$out = array();
	foreach ($list as $name => $g) {
		if (!is_array($g) || empty($g['interface']) || !empty($g['disabled'])) {
			continue;
		}
		$if = $g['friendlyiface'] ?? $g['interface'];
		if (!isset($descr[$if])) {
			/* return_gateways_array liefert teils das echte Interface */
			foreach ($descr as $fif => $d) {
				if (scg_if_real($fif) === $g['interface']) {
					$if = $fif;
				}
			}
		}
		$real = scg_if_real($if);
		$out[(string)($g['name'] ?? $name)] = array('name' => (string)($g['name'] ?? $name), 'if' => $if, 'real' => $real,
			'descr' => $descr[$if] ?? $if, 'ipproto' => $g['ipprotocol'] ?? 'inet',
			'kind' => scg_if_is_tunnel($real) ? 'vpn' : 'wan', 'default' => !empty($g['isdefaultgw']) || !empty($g['defaultgw']));
	}
	return $out;
}

/* Gateway-Gruppen: Name => array(Gateway-Name => Tier) */
function scg_gateway_groups() {
	$out = array();
	foreach ((array)scg_cfg_get('gateways/gateway_group', array()) as $grp) {
		if (!is_array($grp) || empty($grp['name'])) {
			continue;
		}
		$m = array();
		foreach ((array)($grp['item'] ?? array()) as $it) {
			$p = explode('|', (string)$it);
			if ($p[0] !== '') {
				$m[$p[0]] = intval($p[1] ?? 1);
			}
		}
		asort($m);
		$out[$grp['name']] = $m;
	}
	return $out;
}

/* Status der Gateways (pfSense-Ueberwachung): Name => 'online' | 'down' | 'unknown' */
function scg_gw_status() {
	$out = array();
	if (function_exists('return_gateways_status')) {
		foreach ((array)@return_gateways_status(true) as $name => $st) {
			$s = strtolower((string)($st['status'] ?? ''));
			$out[$name] = ($s === 'down' || $s === 'force_down' || strpos($s, 'down') !== false) ? 'down' : ($s === '' ? 'unknown' : 'online');
		}
	}
	return $out;
}

/* Aktives Mitglied einer Gruppe: niedrigstes Tier, das nicht "down" ist; sonst null */
function scg_gw_group_active($group, $status = null) {
	if ($group === SCG_GW_DEFAULT) {
		return scg_gw_default_active($status);
	}
	$groups = scg_gateway_groups();
	if (!isset($groups[$group])) {
		return null;
	}
	$status = $status ?? scg_gw_status();
	foreach ($groups[$group] as $gw => $tier) {
		if (($status[$gw] ?? 'unknown') !== 'down') {
			return $gw;
		}
	}
	return null;
}

/*
 * Gateway, ueber das das Standard-Gateway der pfSense (System > Routing,
 * IPv4) gerade laeuft: eine Gruppe -> deren aktives Mitglied; ein Gateway,
 * das nicht "down" ist -> dieses; sonst (automatisch oder down) das Gateway
 * der aktuellen Standardroute, zuletzt das als Standard markierte.
 */
function scg_gw_default_active($status = null) {
	$def = (string)scg_cfg_get('gateways/defaultgw4', '');
	$groups = scg_gateway_groups();
	if ($def !== '' && isset($groups[$def])) {
		return scg_gw_group_active($def, $status);
	}
	$gws = scg_gateways();
	$status = $status ?? scg_gw_status();
	if ($def !== '' && isset($gws[$def]) && ($status[$def] ?? 'unknown') !== 'down') {
		return $def;
	}
	$o = array();
	exec('/sbin/route -n get default 2>/dev/null', $o);
	foreach ($o as $l) {
		if (preg_match('/^\s*interface:\s*(\S+)/', $l, $m)) {
			foreach ($gws as $name => $g) {
				if ($g['real'] === $m[1] && ($g['ipproto'] ?? 'inet') !== 'inet6') {
					return $name;
				}
			}
		}
	}
	foreach ($gws as $name => $g) {
		if (!empty($g['default']) && ($g['ipproto'] ?? 'inet') !== 'inet6') {
			return $name;
		}
	}
	return null;
}

/* Anzeige eines 'follow'-Ziels */
function scg_gw_follow_label($f) {
	return $f === SCG_GW_DEFAULT ? scg_t('the default gateway of pfSense') : $f;
}

/*
 * Limiter-Paare im Modus "gateway": Nummer (1..) => array('down', 'up', 'gws' => Gateways).
 * Gleiche Limiter bei mehreren Gateways = ein Paar. Gateways mit 'follow'
 * bekommen kein eigenes Paar. Reihenfolge: wie in scg_gateways().
 */
function scg_gw_pairs($s) {
	$pairs = array();
	$idx = array();
	foreach (scg_gateways() as $name => $g) {
		$c = $s['gw'][$name] ?? null;
		if (!is_array($c) || !empty($c['follow']) || ($c['down'] ?? '') === '' || ($c['up'] ?? '') === '') {
			continue;
		}
		$k = $c['down'] . '|' . $c['up'];
		if (!isset($idx[$k])) {
			$idx[$k] = count($pairs) + 1;
			$pairs[$idx[$k]] = array('down' => $c['down'], 'up' => $c['up'], 'gws' => array());
		}
		$pairs[$idx[$k]]['gws'][] = $name;
	}
	return $pairs;
}

/*
 * Paar-Nummer eines Gateways oder null. Bei 'follow' das Paar des aktiven
 * Mitglieds der Gruppe ($active = Gateway-Name, sonst aus dem Status).
 */
function scg_gw_pair_of($s, $gw, $active = null) {
	$c = $s['gw'][$gw] ?? null;
	if (!is_array($c)) {
		return null;
	}
	if (!empty($c['follow'])) {
		$gw = $active ?? scg_gw_group_active($c['follow']);
		if ($gw === null) {
			return null;
		}
	}
	foreach (scg_gw_pairs($s) as $n => $p) {
		if (in_array($gw, $p['gws'], true)) {
			return $n;
		}
	}
	return null;
}

/* Gateway mit begrenztem Datenvolumen? */
function scg_gw_cap($s, $gw) {
	return !empty($s['gw'][$gw]['cap']);
}

/* Queue-Name im Modus "gateway": D<Paar>_<Tag>_<Klasse> bzw. U<Paar>_... (max. 32 Zeichen) */
function scg_qname_gw($dir, $n, $tag, $cls) {
	return ($dir == 'down' ? 'D' : 'U') . intval($n) . '_' . $tag . '_' . $cls;
}

/* pf-Tag fuer Interface und Klasse */
function scg_pftag($tag, $cls) {
	return 'SCG_' . $tag . '_' . $cls;
}

/* Tag-Vorschlag aus dem Interface-Namen: nur Buchstaben/Ziffern, gross, max. 10 */
function scg_tag_suggest($descr) {
	return substr(strtoupper(preg_replace('/[^A-Za-z0-9]/', '', (string)$descr)), 0, 10);
}

/* ------------------------------------------------------------------ */
/* Queues pro Gateway (0.7.0): Teil A - Regeln und Queues              */
/* ------------------------------------------------------------------ */
/*
 * Modus "gateway":
 *  - Interface-Regeln (in, LAN-Seite) setzen nur den pf-Tag SCG_<Tag>_<Klasse>.
 *  - Queues D<n>_/U<n>_<Tag>_<Klasse> unter jedem Limiter-Paar n.
 *  - Gateway-Regeln: match out auf dem Gateway-Interface, tagged SCG_<Tag>_<Klasse>
 *    -> dnpipe U<n>_..., pdnpipe D<n>_... (out = Upload, Antworten = Download).
 *  - VPN-Gateways mit 'follow' bekommen beim Erzeugen das Paar des aktiven
 *    Gruppenmitglieds; scg_gw_follow_refresh() zieht die Regeln bei einem
 *    Wechsel nach.
 */

function scg_gw_mode($s) {
	return is_array($s) && ($s['mode'] ?? 'single') === 'gateway';
}

/* Mindestens ein aktiviertes Interface? */
function scg_gw_has_vlans($s) {
	foreach ((array)($s['vlans'] ?? array()) as $v) {
		if (!empty($v['enable'])) {
			return true;
		}
	}
	return false;
}

/* Beschreibung einer Gateway-Regel: "SCG Gate <Gateway> <Tag>_<Klasse>", Gateway notfalls gekuerzt */
function scg_gw_rule_descr($gw, $tag, $cls) {
	$tail = " {$tag}_{$cls}";
	$room = SCG_DESCR_MAX - strlen(SCG_RTAG3) - strlen($tail);
	return SCG_RTAG3 . substr((string)$gw, 0, max(1, $room)) . $tail;
}

/* Gateway-Regel: Verkehr mit dem Tag eines Interfaces/einer Klasse in die Queues des Paares $n */
function scg_gw_rule($g, $n, $tag, $cls) {
	return array(
		'type' => 'match',
		'interface' => $g['if'],
		'ipprotocol' => (($g['ipproto'] ?? 'inet') === 'inet6') ? 'inet6' : 'inet',
		'direction' => 'out',
		'floating' => 'yes',
		'statetype' => 'keep state',
		'source' => array('any' => ''),
		'destination' => array('any' => ''),
		'tagged' => scg_pftag($tag, $cls),
		'descr' => scg_gw_rule_descr($g['name'], $tag, $cls),
		/* Richtung out auf dem Gateway = Upload; Antworten = Download */
		'dnpipe' => scg_qname_gw('up', $n, $tag, $cls),
		'pdnpipe' => scg_qname_gw('down', $n, $tag, $cls),
		'scg' => 'yes',
		'scg_gw' => $g['owner'] ?? $g['name'],
	);
}

/*
 * Gateway-Saetze (Issue #32): Ziele (Gateway => Paar) mit gleichem Paar und
 * gleicher IP-Version zusammen. Liefert Liste array('n', 'if' => Interfaces
 * kommagetrennt, 'name' => Anzeigename, 'owner' => Gateways kommagetrennt,
 * 'ipproto'). Reihenfolge wie in scg_gateways().
 */
function scg_gw_rule_sets($targets, $gws) {
	$sets = array();
	foreach ($targets as $name => $n) {
		$ip = (($gws[$name]['ipproto'] ?? 'inet') === 'inet6') ? 'inet6' : 'inet';
		$k = $n . '|' . $ip;
		if (!isset($sets[$k])) {
			$sets[$k] = array('n' => $n, 'ipproto' => $ip, 'names' => array(), 'ifs' => array());
		}
		$sets[$k]['names'][] = $name;
		if (!in_array($gws[$name]['if'], $sets[$k]['ifs'], true)) {
			$sets[$k]['ifs'][] = $gws[$name]['if'];
		}
	}
	$out = array();
	foreach ($sets as $st) {
		$cnt = count($st['names']);
		$out[] = array('n' => $st['n'], 'ipproto' => $st['ipproto'], 'if' => implode(',', $st['ifs']),
			'name' => $st['names'][0] . ($cnt > 1 ? '+' . ($cnt - 1) : ''), 'owner' => implode(',', $st['names']));
	}
	return $out;
}

/* Latenz-Probe im Modus "gateway": eine Regel je Gateway-Interface und Interface-Kanal */
function scg_gw_probe_rule($v, $g, $n, $tos, $cls) {
	$r = scg_latprobe_rule($v, array($g['if']), $tos, $cls);
	$r['descr'] = scg_rule_descr($v['tag'], $cls, 'Latency probe ' . $g['name']);
	$r['dnpipe'] = scg_qname_gw('up', $n, $v['tag'], $cls);
	$r['pdnpipe'] = scg_qname_gw('down', $n, $v['tag'], $cls);
	$r['scg_gw'] = $g['owner'] ?? $g['name'];
	return $r;
}

/*
 * Gateway-Regeln und Latenz-Proben des Plans (Modus "gateway").
 * $plan['follow'] = 'follow'-Gateway => benutztes Paar (null = keins aktiv).
 */
function scg_gw_plan($s, &$plan, $status = null) {
	$status = $status ?? scg_gw_status();
	$gws = scg_gateways();
	$vlans = array();
	foreach ((array)$s['vlans'] as $v) {
		if (!empty($v['enable'])) {
			$vlans[] = $v;
		}
	}
	$classes = array_keys(scg_classes(scg_scheme($s)));
	$targets = array();
	foreach ($gws as $name => $g) {
		$c = $s['gw'][$name] ?? null;
		if (!is_array($c)) {
			continue;
		}
		if (!empty($c['follow'])) {
			$act = scg_gw_group_active($c['follow'], $status);
			$n = ($act === null) ? null : scg_gw_pair_of($s, $name, $act);
			$plan['follow'][$name] = $n;
			if ($n === null) {
				$plan['notes'][] = scg_t('Gateway %s follows %s, but the active member of the group has no limiters. Its traffic is not shaped for now.', $name, scg_gw_follow_label($c['follow']));
				continue;
			}
		} else {
			$n = scg_gw_pair_of($s, $name);
			if ($n === null) {
				continue;
			}
		}
		$targets[$name] = $n;
	}
	/*
	 * Gateways mit demselben Paar (und derselben IP-Version) teilen sich die
	 * Regeln: eine Regel auf allen ihren Interfaces (Issue #32). 'scg_gw' =
	 * alle Gateways, kommagetrennt.
	 */
	$sets = scg_gw_rule_sets($targets, $gws);
	foreach ($sets as $g) {
		foreach ($vlans as $v) {
			foreach ($classes as $cls) {
				$plan['rules'][] = scg_gw_rule($g, $g['n'], $v['tag'], $cls);
			}
		}
	}
	/* Verbindungen aus dem Internet (Issue #19): je Gateway-Satz in dessen Queues */
	if (!empty($s['inbound'])) {
		foreach ($sets as $g) {
			foreach ($vlans as $v) {
				$plan['rules'][] = scg_inbound_rule($v, $g['if'], scg_qname_gw('down', $g['n'], $v['tag'], 'qDefault'),
					scg_qname_gw('up', $g['n'], $v['tag'], 'qDefault'), 'qDefault', $g['ipproto'], $g['owner']);
			}
		}
	}
	if (empty($s['latprobe']) || !$vlans) {
		return;
	}
	$pgws = array();
	foreach ($sets as $g) {
		if ($g['ipproto'] !== 'inet6') {
			$pgws[] = $g;
		}
	}
	if (!$pgws) {
		$plan['notes'][] = scg_t('Latency per interface: no interface with a gateway found, no probe rules created.');
		return;
	}
	$pool = scg_latprobe_tos_pool();
	$lcls = scg_latprobe_class($s);
	$k = 0;
	foreach ($vlans as $v) {
		if ($k >= count($pool)) {
			$plan['notes'][] = scg_t('Latency per interface: only the first %d interfaces are measured.', count($pool));
			break;
		}
		$plan['probes'][$v['tag']] = $pool[$k++];
	}
	foreach ($pgws as $g) {
		foreach ($vlans as $v) {
			if (isset($plan['probes'][$v['tag']])) {
				$plan['rules'][] = scg_gw_probe_rule($v, $g, $g['n'], $plan['probes'][$v['tag']], $lcls);
			}
		}
	}
}

/*
 * Erste Belegung der Gateways beim Wechsel auf "gateway": das Standard-Gateway
 * (bei einer Gruppe als Standard: deren Tier-1-Mitglieder) bekommt die Limiter,
 * die die meisten aktivierten Interfaces bisher nutzen; alle anderen leer.
 * Liefert array(Gateway => array('down', 'up', 'cap' => false, 'follow' => '')).
 */
function scg_gw_prefill($s) {
	$gws = scg_gateways();
	$count = array();
	foreach (array(true, false) as $only) {
		foreach ((array)($s['vlans'] ?? array()) as $v) {
			if (($only && empty($v['enable'])) || ($v['down'] ?? '') === '' || ($v['up'] ?? '') === '' || $v['down'] === $v['up']) {
				continue;
			}
			$k = $v['down'] . '|' . $v['up'];
			$count[$k] = ($count[$k] ?? 0) + 1;
		}
		if ($count) {
			break;
		}
	}
	$down = $up = '';
	if ($count) {
		/* bei Gleichstand gewinnt das zuerst gefundene Paar */
		$best = array_keys($count, max($count))[0];
		list($down, $up) = explode('|', $best, 2);
	}
	$def = array();
	foreach ($gws as $name => $g) {
		if (!empty($g['default'])) {
			$def[$name] = true;
		}
	}
	if (!$def) {
		$groups = scg_gateway_groups();
		foreach (array('gateways/defaultgw4', 'gateways/defaultgw6') as $p) {
			$d = (string)scg_cfg_get($p, '');
			if (isset($gws[$d])) {
				$def[$d] = true;
			} elseif (isset($groups[$d]) && $groups[$d]) {
				$tier = reset($groups[$d]);
				foreach ($groups[$d] as $m => $t) {
					if ($t == $tier && isset($gws[$m])) {
						$def[$m] = true;
					}
				}
			}
		}
	}
	if (!$def) {
		foreach ($gws as $name => $g) {
			if ($g['kind'] === 'wan') {
				$def[$name] = true;
				break;
			}
		}
	}
	$out = array();
	foreach ($gws as $name => $g) {
		$on = isset($def[$name]) && $down !== '';
		$out[$name] = array('down' => $on ? $down : '', 'up' => $on ? $up : '', 'cap' => false, 'follow' => '');
	}
	/* alle anderen Gateways (auch VPN) starten ungeshapt; die Empfehlung zeigt die Seite (issue #34) */
	return $out;
}

/*
 * Wie laeuft der Transport eines VPN-Gateways (issue #29)?
 * Liefert array('type' => 'openvpn'|'wireguard'|'other', 'bind' => Interface-
 * Einstellung des OpenVPN-Clients ('' wenn unbekannt), 'follow' => Gruppe |
 * SCG_GW_DEFAULT | '', 'gw' => WAN-Gateway, dessen Limiter er teilt, oder '').
 *  - OpenVPN mit Gateway-Gruppe als Interface: der Gruppe folgen (pfSense
 *    startet den Client beim Gruppenwechsel neu)
 *  - OpenVPN an ein WAN-Interface (oder eine VIP darauf) gebunden: Limiter
 *    dieses WAN-Gateways
 *  - OpenVPN "any", WireGuard, Rest: dem Standard-Gateway folgen
 * 'server' => true bei OpenVPN-Servern (ovpns): Voreinstellung ungeshapt,
 * Hinweis ohne Warnung (issue #30).
 */
function scg_gw_vpn_transport($g, $gws = null) {
	$gws = $gws ?? scg_gateways();
	$real = (string)($g['real'] ?? '');
	$r = array('type' => 'other', 'bind' => '', 'follow' => SCG_GW_DEFAULT, 'gw' => '', 'server' => false);
	if (preg_match('/^(wg\d|tun_wg)/', $real)) {
		$r['type'] = 'wireguard';
		return $r;
	}
	if (!preg_match('/^ovpn([cs])(\d+)$/', $real, $m)) {
		return $r;
	}
	$r['type'] = 'openvpn';
	$r['server'] = ($m[1] === 's');
	$bind = null;
	foreach ((array)scg_cfg_get($m[1] === 'c' ? 'openvpn/openvpn-client' : 'openvpn/openvpn-server', array()) as $c) {
		if (is_array($c) && (string)($c['vpnid'] ?? '') === $m[2]) {
			$bind = (string)($c['interface'] ?? '');
		}
	}
	if ($bind === null) {
		return $r;
	}
	$r['bind'] = $bind;
	$if = $bind;
	if (strpos($if, '_vip') === 0) {
		/* virtuelle IP: deren Interface */
		foreach ((array)scg_cfg_get('virtualip/vip', array()) as $v) {
			if (is_array($v) && '_vip' . ($v['uniqid'] ?? '') === $if) {
				$if = (string)($v['interface'] ?? '');
			}
		}
	}
	if (isset(scg_gateway_groups()[$if])) {
		$r['follow'] = $if;
		return $r;
	}
	foreach ($gws as $wn => $wg) {
		if ($wg['kind'] === 'wan' && $wg['if'] === $if) {
			$r['follow'] = '';
			$r['gw'] = $wn;
			return $r;
		}
	}
	return $r;
}

/* Beim Anwenden benutzte Paare der 'follow'-Gateways (null = Datei entfernen) */
function scg_gw_follow_write($map) {
	if ($map === null) {
		@unlink(SCG_GW_FOLLOW);
		return;
	}
	@file_put_contents(SCG_GW_FOLLOW, json_encode((object)$map));
}

function scg_gw_follow_read() {
	$d = @json_decode((string)@file_get_contents(SCG_GW_FOLLOW), true);
	return is_array($d) ? $d : array();
}

/* Gateway, zu dem eine generierte out-Regel gehoert ('scg_gw', sonst ueber das Interface) */
function scg_gw_rule_owner($r, $gws) {
	if (!empty($r['scg_gw'])) {
		return (string)$r['scg_gw'];
	}
	if (($r['direction'] ?? '') !== 'out' || !(strpos($r['descr'] ?? '', SCG_RTAG3) === 0 || !empty($r['dscp']))) {
		return null;
	}
	foreach ($gws as $name => $g) {
		if (($r['interface'] ?? '') === $g['if']) {
			return $name;
		}
	}
	return null;
}

/*
 * 'follow'-Gateways (VPN ueber eine Gateway-Gruppe) nachziehen: Hat sich das
 * aktive Mitglied einer Gruppe so geaendert, dass ein anderes Limiter-Paar
 * gilt, werden nur die Gateway-Regeln (und Latenz-Proben) dieser Gateways
 * ersetzt, die Firewall neu geladen und die States des Tunnel-Interfaces
 * zurueckgesetzt (sie tragen die alten Queue-Nummern). Ist kein Mitglied mit
 * Limitern aktiv, bleiben die Regeln wie sie sind.
 * $status: Gateway-Status (scg_gw_status), null = aktuell.
 * Liefert die Namen der geaenderten Gateways.
 */
function scg_gw_follow_refresh($status = null) {
	$s = scg_load_settings();
	if (!scg_gw_mode($s)) {
		return array();
	}
	$stored = scg_gw_follow_read();
	if (!$stored) {
		return array();
	}
	/* nur Gateways und Interfaces, die es gerade gibt; geloeschte nie wieder anlegen (issue #35) */
	$gws = scg_gateways();
	$gone = array_diff_key($stored, $gws);
	$stored = array_intersect_key($stored, $gws);
	$plan = scg_build_plan($s, $status ?? scg_gw_status());
	$changed = array();
	foreach ($stored as $gw => $pair) {
		if (!array_key_exists($gw, $plan['follow'])) {
			continue;
		}
		$np = $plan['follow'][$gw];
		if ($np === null || ($pair !== null && (int)$pair === (int)$np)) {
			continue;
		}
		$changed[$gw] = $np;
	}
	if (!$changed) {
		if ($gone) {
			scg_gw_follow_write($stored);
		}
		return array();
	}
	$rules = scg_cfg_get('filter/rule', array());
	if (!is_array($rules)) {
		$rules = array();
	}
	$oldoff = scg_leading_generated_floating($rules);
	$keep = array();
	$old = array();
	$pos = null;
	foreach ($rules as $r) {
		/* alle Gateway-Regeln neu: Saetze mit mehreren Gateways (Issue #32) koennen sich aufteilen */
		if (is_array($r) && scg_is_generated_rule($r) && (!empty($r['scg_gw']) || isset($changed[(string)scg_gw_rule_owner($r, $gws)]))) {
			$old[] = $r;
			if ($pos === null) {
				$pos = count($keep);
			}
			continue;
		}
		$keep[] = $r;
	}
	if ($pos === null) {
		/* bisher keine Regeln (kein Paar aktiv): ans Ende des generierten Blocks */
		$pos = 0;
		while (isset($keep[$pos]) && scg_is_generated_rule($keep[$pos])) {
			$pos++;
		}
	}
	$add = array_values(array_filter($plan['rules'], function($r) {
		return !empty($r['scg_gw']);
	}));
	$new = scg_assign_trackers($add, $keep, scg_generated_rule_trackers($old));
	array_splice($keep, $pos, 0, $new);
	scg_cfg_set('filter/rule', array_values($keep));
	scg_adjust_separators($oldoff, scg_leading_generated_floating($keep));
	$what = array();
	foreach ($changed as $gw => $np) {
		$what[] = "{$gw} -> {$np}";
	}
	write_config("ShaperClassGen: gateway rules followed (" . implode(', ', $what) . ")");
	/* Synchron, damit neue States nach dem Zuruecksetzen schon die neuen Regeln sehen */
	$ferr = scg_filter_reload_sync();
	if ($ferr !== null) {
		syslog(LOG_WARNING, 'ShaperClassGen: pf rejected the ruleset after the gateway rules followed (' . implode(', ', $what) . '); the previous rules stay active: ' . $ferr);
	}
	foreach (array_keys($changed) as $gw) {
		$real = $gws[$gw]['real'] ?? '';
		if ($real !== '' && preg_match('/^[A-Za-z0-9_.]+$/', $real)) {
			exec(SCG_PFCTL . ' -i ' . escapeshellarg($real) . ' -Fs 2>&1');
		}
		$stored[$gw] = $changed[$gw];
	}
	scg_gw_follow_write($stored);
	/* Hinweis, kein Fehler (log_error schreibt auf pfSense 2.9 "ERROR" davor) */
	syslog(LOG_NOTICE, 'ShaperClassGen: gateway rules follow the active group member (' . implode(', ', $what) . ')');
	$o = scg_orphans($s);
	if ($o['ifs'] || $o['gws']) {
		syslog(LOG_NOTICE, 'ShaperClassGen: skipped settings of deleted ' . implode(', ', array_merge(array_keys($o['ifs']), $o['gws'])) .
			' (orphaned, see Class Generator)');
	}
	return array_keys($changed);
}

/* ------------------------------------------------------------------ */
/* Queues pro Gateway (0.7.0), Part B: Klassen-Generator-Seite         */
/* ------------------------------------------------------------------ */

/* Gateway-Einstellungen aus dem Formular: $post = $_POST, Ergebnis = neues $s['gw'] */
function scg_gw_parse_post($s, $post) {
	$gw = is_array($s['gw'] ?? null) ? $s['gw'] : array();
	foreach (scg_gateways() as $name => $g) {
		$d = trim((string)($post['gw_down'][$name] ?? ''));
		$u = trim((string)($post['gw_up'][$name] ?? ''));
		$c = array('down' => $d, 'up' => $u, 'cap' => $g['kind'] == 'wan' && !empty($post['gw_cap'][$name]), 'follow' => '');
		if (strpos($d, 'follow:') === 0) {
			/* VPN: folgt dem aktiven Mitglied einer Gateway-Gruppe, keine eigenen Limiter */
			$c = array('down' => '', 'up' => '', 'cap' => false, 'follow' => substr($d, 7));
		}
		$gw[$name] = $c;
	}
	return $gw;
}

/* Limiter, die ein "follow"-Gateway der Gruppe gerade nutzt: array(down, up) oder null */
function scg_gw_follow_now($s, $group, $status = null) {
	$active = scg_gw_group_active($group, $status);
	if ($active === null) {
		return null;
	}
	$n = scg_gw_pair_of($s, $active);
	$pairs = scg_gw_pairs($s);
	return ($n !== null && isset($pairs[$n])) ? array($pairs[$n]['down'], $pairs[$n]['up']) : null;
}

/*
 * Pruefung im Modus "gateway": Limiter je Gateway, follow, Tags.
 * Haengt Fehler an $errors an; Rueckgabe = Zahl der Gateways mit eigenen Limitern.
 */
function scg_validate_gw($s, &$errors) {
	$pipes = scg_pipes();
	$gws = scg_gateways();
	$groups = scg_gateway_groups();
	$asdown = array();
	$asup = array();
	$owned = 0;
	foreach ((array)($s['gw'] ?? array()) as $name => $c) {
		if (!is_array($c) || !isset($gws[$name])) {
			/* Gateway gibt es nicht (mehr): Eintrag bleibt, wird nicht benutzt */
			continue;
		}
		$f = (string)($c['follow'] ?? '');
		if ($f !== '') {
			if ($gws[$name]['kind'] != 'vpn') {
				$errors[] = scg_t('%s: only VPN gateways can follow a gateway group.', $name);
			} elseif ($f !== SCG_GW_DEFAULT && !isset($groups[$f])) {
				$errors[] = scg_t('%s: gateway group "%s" does not exist.', $name, $f);
			}
			continue;
		}
		$d = (string)($c['down'] ?? '');
		$u = (string)($c['up'] ?? '');
		if (($d === '') != ($u === '')) {
			$errors[] = scg_t('%s: select a download and an upload limiter, or none.', $name);
			continue;
		}
		if ($d === '') {
			continue;
		}
		$ok = true;
		foreach (array_unique(array($d, $u)) as $p) {
			if (!isset($pipes[$p])) {
				$errors[] = scg_t('%s: limiter "%s" does not exist.', $name, $p);
				$ok = false;
			}
		}
		if ($d === $u) {
			$errors[] = scg_t('%s: download and upload limiter must be different.', $name);
			$ok = false;
		}
		if ($ok) {
			$owned++;
			$asdown[$d] = true;
			$asup[$u] = true;
		}
	}
	foreach (array_keys(array_intersect_key($asdown, $asup)) as $p) {
		$errors[] = scg_t('Limiter "%s" is used for download on one gateway and for upload on another.', $p);
	}
	if ($owned == 0) {
		$errors[] = scg_t('Queues per gateway: assign a download and an upload limiter to at least one gateway.');
	}
	$tags = array();
	foreach ((array)($s['vlans'] ?? array()) as $v) {
		if (empty($v['enable'])) {
			continue;
		}
		$t = (string)($v['tag'] ?? '');
		if (!preg_match('/^[A-Za-z0-9]{1,10}$/', $t)) {
			$errors[] = scg_t('Tag for %s must be 1-10 characters [A-Za-z0-9].', $v['if']);
		} elseif (isset($tags[strtolower($t)])) {
			$errors[] = scg_t('Tag "%s" is used twice.', $t);
		}
		$tags[strtolower($t)] = true;
	}
	return $owned;
}
