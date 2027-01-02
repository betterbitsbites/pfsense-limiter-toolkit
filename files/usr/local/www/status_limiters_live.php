<?php
/*
 * status_limiters_live.php
 *
 * Live view of all limiters (dummynet), their child queues, the interfaces
 * and the Autorate service. Works with any limiters, not only with the
 * class generator.
 * Licensed under the Apache License, Version 2.0
 */

##|+PRIV
##|*IDENT=page-status-limiterslive
##|*NAME=Status: Limiters Live
##|*DESCR=Allow access to the 'Status: Limiters Live' page.
##|*MATCH=status_limiters_live.php*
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
require_once("/usr/local/pkg/shaperclassgen.inc");
require_once("/usr/local/pkg/shaperclassgen_autorate.inc");

/*
 * Konfigurationsabhaengige Werte der Seite. Werden bei jeder Abfrage mitgeschickt,
 * damit Prioritaeten, Zuordnungen und Limiter ohne Neuladen aktuell bleiben.
 * ew = erwartetes Queue-Gewicht je Tag und Klasse (Klassengewicht x Faktor), um
 * gespeicherte, aber noch nicht erzeugte Aenderungen zu erkennen.
 */
function scg_live_cfg() {
	$c = array('factors' => array(), 'shaped' => array(), 'down' => array(), 'up' => array(), 'ew' => array(), 'ifdescr' => array(),
		'latprobe' => false, 'lang' => scg_lang());
	$set = scg_load_settings();
	$c['latprobe'] = !empty($set['latprobe']);
	$classes = scg_classes($set);
	$descr = get_configured_interface_with_descr();
	$gwmode = ($set['mode'] ?? 'single') === 'gateway';
	foreach ((array)($set['vlans'] ?? array()) as $v) {
		if (empty($v['enable']) || empty($v['tag'])) {
			continue;
		}
		$f = floatval($v['factor']);
		$c['factors'][$v['tag']] = $f;
		$c['shaped'][$v['if']] = $v['tag'];
		$c['ifdescr'][$v['tag']] = $descr[$v['if']] ?? $v['if'];
		/* Im Modus "gateway" gelten die Limiter je Gateway, nicht je Interface */
		if (!$gwmode && !empty($v['down'])) {
			$c['down'][$v['down']] = true;
		}
		if (!$gwmode && !empty($v['up'])) {
			$c['up'][$v['up']] = true;
		}
		foreach ($classes as $cls => $d) {
			$w = (int)round(intval($set['classes'][$cls]['weight'] ?? $d['weight']) * $f);
			$c['ew'][$v['tag']][$cls] = max(1, min(100, $w));
		}
	}
	if ($gwmode) {
		/* Queues pro Gateway: alle Limiter-Paare, je Limiter die Gateways und ob das Paar aktiv ist */
		$c['mode'] = 'gateway';
		$c['pipes'] = array();
		$ar = scg_ar_status();
		list($c['gwactive'], $c['gwpair']) = scg_live_gw_active($set, $ar);
		/*
		 * Mehrere Gateways gleichzeitig (Issue #22): ein Autorate-Prozess je
		 * Paar; 'gws' im Hauptstatus. Aktiv = Prozess regelt ('control').
		 */
		$multi = is_array($ar) && !empty($ar['multi']) && is_array($ar['gws'] ?? null);
		$c['multi'] = $multi;
		$c['primary'] = $multi ? ($ar['primary'] ?? null) : null;
		$c['gwlist'] = $multi ? array_keys($ar['gws']) : array();
		foreach (scg_gw_pairs($set) as $n => $p) {
			$state = null;
			$ctl = null;
			if ($multi) {
				list($ctl, $state) = scg_live_pair_state($p['gws'], $ar['gws']);
			}
			foreach (array('down', 'up') as $d) {
				$c[$d][$p[$d]] = true;
				$c['pipes'][$p[$d]] = array('pair' => $n, 'dir' => $d, 'gws' => $p['gws'],
					'active' => $multi ? $state === 'control' : $c['gwpair'] === $n);
				if ($multi) {
					$c['pipes'][$p[$d]]['state'] = $state;
					$c['pipes'][$p[$d]]['gw'] = $ctl;
				}
			}
		}
		$c['pipes'] = (object)$c['pipes'];
	} else {
		foreach (array('down', 'up') as $d) {
			if (!empty($set['autorate'][$d]['pipe'])) {
				$c[$d][$set['autorate'][$d]['pipe']] = true;
			}
		}
	}
	foreach (array('factors', 'shaped', 'down', 'up', 'ew', 'ifdescr') as $k) {
		$c[$k] = (object)$c[$k];
	}
	return $c;
}

/*
 * Zustand eines Limiter-Paars bei mehreren Autorate-Prozessen: array(Gateway
 * des Prozesses | null, Zustand). Zustand = gwstate des Prozesses eines
 * Gateways des Paars (control, idle, sleeping, down, paused); ohne Prozess 'off'.
 */
function scg_live_pair_state($pairgws, $gws) {
	$found = null;
	foreach ((array)$pairgws as $gw) {
		if (!isset($gws[$gw]) || !is_array($gws[$gw])) {
			continue;
		}
		$st = (string)($gws[$gw]['gwstate'] ?? '');
		if (!in_array($st, array('control', 'idle', 'sleeping', 'down', 'paused'), true)) {
			$st = 'off';
		}
		if ($found === null || $st === 'control') {
			$found = array($gw, $st);
		}
	}
	return $found ?? array(null, 'off');
}

/*
 * Gateway fuer Graphen und Langzeitverlauf: der gewuenschte, wenn ein Prozess
 * dafuer laeuft (bzw. ein Verlauf existiert), sonst null (= Hauptstatus).
 */
function scg_live_gw_param($gw) {
	$gw = (string)$gw;
	if ($gw === '' || !preg_match('/^[A-Za-z0-9_.-]{1,64}$/', $gw)) {
		return null;
	}
	return array_key_exists($gw, scg_gateways()) ? $gw : null;
}

/*
 * Aktives Gateway und Paar im Modus "gateway": array(Gateway | null, Paar | null).
 * 1. Autorate-Status (gwactive/gwpair), 2. Gateway am Interface der
 * Standardroute, 3. Standard-Gateway der Konfiguration (Gruppe: aktives
 * Mitglied), 4. Gateway mit Standard-Kennzeichen.
 */
function scg_live_gw_active($set, $ar = null) {
	if (is_array($ar) && !empty($ar['gwactive'])) {
		$gw = (string)$ar['gwactive'];
		$n = isset($ar['gwpair']) && $ar['gwpair'] !== null ? intval($ar['gwpair']) : scg_gw_pair_of($set, $gw);
		return array($gw, $n);
	}
	$gws = scg_gateways();
	$cand = array();
	$rif = scg_ar_default_iface();
	if ($rif !== null) {
		foreach ($gws as $name => $g) {
			if ($g['real'] === $rif && ($g['ipproto'] ?? 'inet') !== 'inet6') {
				$cand[] = $name;
			}
		}
	}
	$def = (string)scg_cfg_get('gateways/defaultgw4', '');
	if ($def !== '' && $def !== '-') {
		$groups = scg_gateway_groups();
		$cand[] = isset($groups[$def]) ? scg_gw_group_active($def) : $def;
	}
	foreach ($gws as $name => $g) {
		if (!empty($g['default']) && ($g['ipproto'] ?? 'inet') !== 'inet6') {
			$cand[] = $name;
		}
	}
	foreach ($cand as $gw) {
		if ($gw !== null && ($n = scg_gw_pair_of($set, $gw)) !== null) {
			return array($gw, $n);
		}
	}
	return array($cand ? $cand[0] : null, null);
}

if (isset($_GET['getstats'])) {
	header("Content-Type: application/json");
	header("Cache-Control: no-store");
	$snap = scg_dn_snapshot();
	$snap['autorate'] = scg_ar_status();
	$snap['ifaces'] = scg_if_counters();
	$snap['cfg'] = scg_live_cfg();
	$snap['filtererr'] = scg_filter_load_error();
	echo json_encode($snap);
	exit;
}

/* Verbindungen, die an den Limitern vorbei laufen koennen (nur wenn das Panel offen ist) */
if (isset($_GET['conns'])) {
	header("Content-Type: application/json");
	header("Cache-Control: no-store");
	$r = scg_conn_list();
	/* Issue #18: "not shaped" split into its parts, counters over the same window */
	$lc = scg_live_cfg();
	$ctr = scg_unshaped_counters((array)$lc['down'], (array)$lc['up']);
	$prevc = json_decode((string)@file_get_contents(SCG_UNSHAPED_SNAP), true);
	@file_put_contents(SCG_UNSHAPED_SNAP, json_encode(array('t' => $r['t'], 'c' => $ctr)));
	$r['breakdown'] = null;
	$cdt = is_array($prevc) ? $r['t'] - (float)($prevc['t'] ?? 0) : 0;
	if (!empty($r['sums']['ok']) && $cdt > 0.5 && $cdt < 120 && is_array($prevc['c'] ?? null)) {
		$shaped = array();
		foreach ((array)$lc['shaped'] as $if => $tag) {
			$shaped[scg_if_real($if)] = $tag;
		}
		$r['breakdown'] = scg_unshaped_breakdown($r['sums'], scg_unshaped_rates($prevc['c'], $ctr, $cdt), $shaped);
	}
	unset($r['sums']);
	echo json_encode($r);
	exit;
}

/* Actions that change something (kill states, tunable, re-create limiters) need the
   Class Generator privilege too; the status page privilege alone only shows */
$scg_may_change = !function_exists('isAllowedPage') || isAllowedPage('firewall_shaper_classgen.php');
if ($_POST && !$scg_may_change && in_array($_POST['act'] ?? '', array('killconn', 'resetif', 'fixexpire', 'recreate'), true)) {
	if (in_array($_POST['act'], array('killconn', 'resetif'), true)) {
		header("Content-Type: application/json");
		echo json_encode(array('error' => scg_t('Not allowed: this needs the privilege for Firewall > Shaper Class Generator.')));
		exit;
	}
	$_POST = array();
}

/* Einzelne Verbindung beenden / alle Verbindungen eines Interfaces zuruecksetzen (AJAX) */
if ($_POST && in_array($_POST['act'] ?? '', array('killconn', 'resetif'), true)) {
	header("Content-Type: application/json");
	header("Cache-Control: no-store");
	if ($_POST['act'] === 'killconn') {
		echo json_encode(array('killed' => scg_conn_kill($_POST['ids'] ?? '')));
	} else {
		$n = scg_if_reset_states((string)($_POST['if'] ?? ''));
		echo json_encode($n === null ? array('error' => scg_t('Unknown interface.')) : array('killed' => $n));
	}
	exit;
}

/* Langzeitverlauf (Minutenwerte des Autorate-Dienstes) */
if (isset($_GET['longhist'])) {
	header("Content-Type: application/json");
	header("Cache-Control: no-store");
	/* Mehrere Gateways: Verlauf des gewaehlten Gateways (eigene Datei je Prozess) */
	$gw = scg_live_gw_param($_GET['gw'] ?? '');
	$r = scg_ar_long_series((int)($_GET['hours'] ?? 24), $gw);
	$r['now'] = time();
	$r['gw'] = $gw;
	$st = ($gw !== null ? scg_ar_status($gw) : null) ?? scg_ar_status();
	$r['threshold'] = $st ? floatval($st['threshold'] ?? 30) : 30;
	echo json_encode($r);
	exit;
}

$fixmsg = '';
if ($_POST && ($_POST['act'] ?? '') == 'fixexpire') {
	scg_dn_fix_expire();
	$fixmsg = scg_t('net.inet.ip.dummynet.expire=0 set (active immediately and saved as system tunable).');
}
$aqmmsg = '';
if ($_POST && ($_POST['act'] ?? '') == 'recreate') {
	$rc = scg_dn_recreate();
	if ($rc === null) {
		$aqmmsg = array(scg_t('The limiter rules (/tmp/rules.limiter) were not found. Reload the firewall (Status > Filter Reload) and try again.'), 'danger');
	} elseif ($rc[1] == 0) {
		$aqmmsg = array(scg_t('Limiters re-created: AQM is active again on %d queues.', $rc[0]), 'success');
	} else {
		$aqmmsg = array(scg_t('AQM is still not active on %d queues. A limiter is probably used directly by a rule (not only through its queues); then only a reboot helps.', $rc[1]), 'warning');
	}
}
$expire = scg_dn_expire();

$pgtitle = array(gettext("Status"), "Limiter Live");
$shortcut_section = "trafficshaper-limiters";

$scg_cfg = scg_live_cfg();

include("head.inc");

scg_tabs('live');

if ($fixmsg) {
	print_info_box(htmlspecialchars($fixmsg), 'success');
}
if ($aqmmsg) {
	print_info_box(htmlspecialchars($aqmmsg[0]), $aqmmsg[1]);
}
?>
<div class="alert alert-danger" id="scg_filtererr" style="display:none"></div>
<div class="alert alert-warning" id="scg_aqmwarn" style="display:none">
	<form method="post" action="status_limiters_live.php" style="margin:0">
		<?=scg_t('<b>AQM (CoDel) is not active on <span id="scg_aqmcount">0</span> queues.</b> The kernel rejects AQM while a limiter carries traffic ("config_aqm: flowset busy"), so queues changed during operation run as tail drop with a full-length queue and much higher latency. Re-creating the affected limiters attaches the queues to a fresh scheduler; traffic through them is interrupted for a moment.')?>
		<input type="hidden" name="act" value="recreate">
		<?php if ($scg_may_change): ?><button type="submit" class="btn btn-sm btn-warning" style="margin-left:8px"><?php else: ?><button type="button" class="btn btn-sm btn-default" disabled style="margin-left:8px" title="<?=htmlspecialchars(scg_t('Not allowed: this needs the privilege for Firewall > Shaper Class Generator.'))?>"><?php endif; ?><i class="fa-solid fa-rotate"></i> <?=scg_t('Re-create limiters')?></button>
	</form>
</div>
<?php
if ($expire !== null && $expire !== 0) {
?>
<div class="alert alert-warning">
	<form method="post" action="status_limiters_live.php" style="margin:0">
		<?=scg_t('<b>Counters are unstable.</b> dummynet deletes a queue as soon as it is briefly empty (<code>net.inet.ip.dummynet.expire=%d</code>) and resets its counters. Queue rates jump as a result; limiter totals are not affected. With <code>expire=0</code> empty queues are kept. This does not change shaping and costs little memory (for limiters with a mask, one entry per address stays until the next reload).', intval($expire))?>
		<input type="hidden" name="act" value="fixexpire">
		<?php if ($scg_may_change): ?><button type="submit" class="btn btn-sm btn-warning" style="margin-left:8px"><?php else: ?><button type="button" class="btn btn-sm btn-default" disabled style="margin-left:8px" title="<?=htmlspecialchars(scg_t('Not allowed: this needs the privilege for Firewall > Shaper Class Generator.'))?>"><?php endif; ?><i class="fa-solid fa-wrench"></i> <?=scg_t('Set expire=0')?></button>
	</form>
</div>
<?php
}
?>
<style>
	.scg-bar { position: relative; height: 16px; min-width: 120px; background: rgba(128,128,128,.18); border-radius: 3px; overflow: hidden; }
	.scg-bar > span { position: absolute; left: 0; top: 0; bottom: 0; background: #2f9e75; transition: width .4s; }
	.scg-bar.scg-high > span { background: #d89b2b; }
	.scg-bar.scg-full > span { background: #ff5c5c; }
	/* Queue bars with fair-share tick (test): colour by state, tick = fair share */
	.scg-bar.scg-q-free > span { background: #2f9e75; }
	.scg-bar.scg-q-share > span { background: #d89b2b; }
	.scg-bar.scg-q-throttled > span { background: #ff5c5c; }
	.scg-bar.scg-q-idle > span { background: #9aa4b2; }
	.scg-bar > i.scg-tick { position: absolute; top: 0; bottom: 0; width: 2px; margin-left: -1px; background: #e6e6e6; box-shadow: 0 0 0 1px rgba(0,0,0,.65); }
	.scg-num { text-align: right; white-space: nowrap; font-variant-numeric: tabular-nums; }
	.scg-idle { opacity: .45; }
	.scg-matrix td, .scg-matrix th { text-align: right; white-space: nowrap; }
	.scg-matrix td:first-child, .scg-matrix th:first-child { text-align: left; }
	.scg-matrix .scg-dir { font-size: 85%; opacity: .8; }
	.scg-spark { width: 100%; height: 60px; display: block; }
	.scg-spark .lim { fill: none; stroke: #d89b2b; stroke-width: 1.5; }
	.scg-spark .ach { fill: rgba(47,158,117,.35); stroke: #2f9e75; stroke-width: 1; }
	.scg-spark .dly { fill: none; stroke: #ff5c5c; stroke-width: 1.5; }
	/* Red that is readable on dark and light backgrounds */
	.scg-hot { color: #ff5c5c !important; font-weight: 600; }
	.scg-legend span { display: inline-block; margin-right: 12px; font-size: 85%; }
	.scg-legend i { display: inline-block; width: 10px; height: 3px; vertical-align: middle; margin-right: 4px; }
	.scg-group td { font-size: 85%; opacity: .75; text-transform: uppercase; letter-spacing: .04em; padding-top: 10px !important; }
	#scg_status { margin-left: 10px; }
	.scg-lat { width: 100%; height: 140px; display: block; }
	.scg-comb-wrap { position: relative; }
	.scg-comb { width: 100%; height: 240px; display: block; }
	.scg-comb text { fill: currentColor; font-size: 10px; opacity: .7; }
	.scg-comb .band { fill: rgba(255,92,92,.22); stroke: none; }
	.scg-comb .lat { fill: none; stroke: #ff5c5c; stroke-width: 1.8; }
	.scg-comb .thr { fill: none; stroke: #9aa4b2; stroke-width: 1; stroke-dasharray: 2,3; opacity: .9; }
	.scg-comb .dfill { fill: rgba(59,143,217,.14); stroke: none; }
	.scg-comb .dach { fill: none; stroke: #3b8fd9; stroke-width: 1.4; }
	.scg-comb .dlim { fill: none; stroke: #3b8fd9; stroke-width: 1.2; stroke-dasharray: 5,3; }
	.scg-comb .uach { fill: none; stroke: #e8892b; stroke-width: 1.6; }
	.scg-comb .ulim { fill: none; stroke: #e8892b; stroke-width: 1.2; stroke-dasharray: 5,3; }
	.scg-comb .cur { stroke: currentColor; stroke-opacity: .5; stroke-dasharray: 2,2; }
	.scg-comb-tip { position: absolute; top: 6px; pointer-events: none; z-index: 5; padding: 6px 8px; font-size: 85%;
		background: rgba(25,25,25,.92); color: #fff; border-radius: 4px; white-space: nowrap; }
	.scg-lat .band { fill: rgba(255,92,92,.28); stroke: none; }
	.scg-lat .avg { fill: none; stroke: #ff5c5c; stroke-width: 1.6; }
	.scg-lat .base { fill: none; stroke: #2f9e75; stroke-width: 1.2; stroke-dasharray: 4,3; }
	.scg-lat .thr { fill: none; stroke: #d89b2b; stroke-width: 1; stroke-dasharray: 2,3; }
	.scg-lat .loss { fill: #ff5c5c; }
	.scg-lat text { fill: currentColor; font-size: 10px; opacity: .7; }
	.scg-kpi { display: inline-block; margin-right: 18px; }
	.scg-kpi b { font-size: 120%; }
	.scg-toggle { font-weight: normal; margin: 0 0 0 10px; font-size: 85%; }
	.panel.scg-collapsed > :not(.panel-heading) { display: none; }
	.panel.scg-collapsed > .panel-heading { border-bottom: 0; }
	.scg-ilat td { vertical-align: middle !important; }
	.scg-ilat tr.scg-ref td { border-bottom: 2px solid rgba(128,128,128,.35); }
	.scg-lbar { position: relative; height: 14px; min-width: 140px; background: rgba(128,128,128,.14); border-radius: 3px; overflow: hidden; }
	.scg-lbar > .p95 { position: absolute; left: 0; top: 0; bottom: 0; background: rgba(59,143,217,.35); transition: width .4s; }
	.scg-lbar > .avg { position: absolute; left: 0; top: 0; bottom: 0; background: #3b8fd9; transition: width .4s; }
	.scg-ref .scg-lbar > .p95 { background: rgba(154,164,178,.4); }
	.scg-ref .scg-lbar > .avg { background: #9aa4b2; }
	.scg-ispark { width: 120px; height: 24px; display: block; }
	.scg-ispark path { fill: none; stroke: #3b8fd9; stroke-width: 1.3; }
	.scg-ref .scg-ispark path { stroke: #9aa4b2; }
</style>

<div class="panel panel-default">
	<div class="panel-body">
		<form class="form-inline" method="get" onsubmit="return false;">
			<label><?=scg_t('Refresh')?>
				<select class="form-control input-sm" id="scg_interval">
					<option value="1000">1 s</option>
					<option value="2000" selected>2 s</option>
					<option value="5000">5 s</option>
					<option value="10000">10 s</option>
				</select>
			</label>
			&nbsp;
			<label><input type="checkbox" id="scg_hideidle"> <?=scg_t('Hide idle queues')?></label>
			<select class="form-control input-sm" id="scg_idlemode" title="<?=htmlspecialchars(scg_t('When a queue counts as idle. Flows: a connection is assigned to the queue even if it is quiet right now – useful to check the classification.'))?>">
				<option value="rate" selected><?=scg_t('below 5 Kbit/s')?></option>
				<option value="flows"><?=scg_t('below 5 Kbit/s and no flows')?></option>
			</select>
			&nbsp;
			<label><input type="checkbox" id="scg_idleifs"> <?=scg_t('Show idle interfaces')?></label>
			&nbsp;
			<label><input type="checkbox" id="scg_showvpn"> <?=scg_t('Show VPN tunnels')?></label>
			&nbsp;
			<label><?=scg_t('Unit')?>
				<select class="form-control input-sm" id="scg_unit">
					<option value="bit" selected>bit/s</option>
					<option value="byte">Byte/s</option>
				</select>
			</label>
			<span id="scg_gwselwrap" style="display:none">&nbsp;
			<label title="<?=htmlspecialchars(scg_t('Several gateways are controlled at once. Choose whose latency and throughput the graphs show.'))?>"><?=scg_t('Graphs for')?>
				<select class="form-control input-sm" id="scg_gwsel"></select>
			</label>
			</span>
			<button type="button" class="btn btn-sm btn-default" id="scg_pause"><i class="fa-solid fa-pause"></i> <?=scg_t('Pause')?></button>
			<span id="scg_status" class="text-muted"></span>
		</form>
		<p class="help-block" style="margin-bottom:0"><?=scg_t('Rates are calculated from the difference between two queries of <code>dnctl</code> and the interface counters. Bar = share of the limiter bandwidth.<br><b>Limiter set correctly?</b> Check with downloads in two interfaces whether the split matches the weights. If both share about equally despite different weights, the limiter is still too high.')?></p>
	</div>
</div>

<div id="scg_cfghint"></div>
<div id="scg_combined"></div>
<div id="scg_long"></div>
<div id="scg_latency"></div>
<div id="scg_iflat"></div>
<div id="scg_autorate"></div>
<div id="scg_ifaces"></div>
<div id="scg_conns"></div>
<div id="scg_matrix"></div>
<div id="scg_pipes"><div class="panel panel-default"><div class="panel-body"><?=scg_t('Loading data ...')?></div></div></div>

<script type="text/javascript">
//<![CDATA[
events.push(function() {
	var I18N = <?=json_encode((object)scg_t_dict())?>;
	var STATES = <?=json_encode((object)scg_ar_state_texts())?>;
	/* Translate; %s placeholders are replaced in order */
	function t(s) {
		var r = I18N[s] !== undefined ? I18N[s] : s;
		for (var i = 1; i < arguments.length; i++) { var v = String(arguments[i]); r = r.replace('%s', function() { return v; }); }
		return r;
	}

	var prev = null, timer = null, paused = false;

	/* Remember settings per browser */
	function store(k, v) { try { localStorage.setItem('scg_live_' + k, v); } catch (e) {} }
	function load(k) { try { return localStorage.getItem('scg_live_' + k); } catch (e) { return null; } }
	var sv;
	if ((sv = load('interval')) !== null) $('#scg_interval').val(sv);
	if ((sv = load('unit')) !== null) $('#scg_unit').val(sv);
	if ((sv = load('idlemode')) !== null) $('#scg_idlemode').val(sv);
	$('#scg_hideidle').prop('checked', load('hideidle') !== '0');
	$('#scg_idleifs').prop('checked', load('idleifs') === '1');
	$('#scg_showvpn').prop('checked', load('showvpn') !== '0');
	/*
	 * Show/hide per panel: every panel with data-scg-sec gets a "Show"
	 * checkbox in its heading; hidden panels keep only the heading. The state
	 * is remembered per browser (old keys "ifaces"/"matrix" stay valid).
	 */
	function secKey(k) { return k === 'ifaces' || k === 'matrix' ? k : 'sec_' + k; }
	function applyToggles() {
		$('.panel[data-scg-sec]').each(function() {
			var p = $(this), on = load(secKey(p.attr('data-scg-sec'))) !== '0';
			var h = p.children('.panel-heading').children('.panel-title');
			if (!h.length) return;
			if (!h.children('.scg-toggle').length)
				h.prepend('<label class="pull-right scg-toggle"><input type="checkbox" class="scg-sec-show"> ' + t('Show') + '</label>');
			h.children('.scg-toggle').find('input').prop('checked', on);
			p.toggleClass('scg-collapsed', !on);
		});
	}
	$(document).on('change', '.scg-sec-show', function() {
		var p = $(this).closest('.panel[data-scg-sec]');
		store(secKey(p.attr('data-scg-sec')), this.checked ? '1' : '0');
		p.toggleClass('scg-collapsed', !this.checked);
	});
	$('#scg_interval, #scg_unit, #scg_idlemode').on('change', function() { store(this.id.replace('scg_', ''), $(this).val()); });
	$('#scg_hideidle, #scg_idleifs, #scg_showvpn').on('change', function() { store(this.id.replace('scg_', ''), this.checked ? '1' : '0'); });

	var CLASS_ORDER = ['qControl', 'qACK', 'qRealtime', 'qVoIP', 'qGames', 'qInteractive', 'qOthersHigh', 'qDefault', 'qOthersLow', 'qBulk', 'qP2P'];
	var CFG = <?=json_encode($scg_cfg)?>;
	var MAYCHANGE = <?=json_encode((bool)$scg_may_change)?>;
	var FACTORS = CFG.factors, SHAPED = CFG.shaped, DOWNPIPES = CFG.down, UPPIPES = CFG.up, EW = CFG.ew;
	var LANG_AT_LOAD = CFG.lang;
	/* Konfiguration aus jeder Abfrage uebernehmen; nur ein Sprachwechsel braucht Neuladen */
	function applyCfg(c) {
		if (!c) return;
		FACTORS = c.factors; SHAPED = c.shaped; DOWNPIPES = c.down; UPPIPES = c.up; EW = c.ew;
		CFG = c;
		renderGwSel();
		$('#scg_cfghint').html(c.lang !== LANG_AT_LOAD ? '<div class="alert alert-info" style="margin-bottom:10px">' +
			t('The language setting changed. Reload the page to switch the texts.') + '</div>' : '');
	}

	/*
	 * Several gateways at once (mode "gateway", one Autorate process per pair):
	 * the graphs show one gateway, chosen per browser; '' = the gateway of the
	 * default route (primary).
	 */
	var GWSEL = load('gw') || '', gwSelSig = null;
	function gwList() { return CFG.multi && CFG.gwlist ? CFG.gwlist : []; }
	function gwChosen() {
		var l = gwList();
		if (!l.length) return null;
		if (GWSEL && l.indexOf(GWSEL) >= 0) return GWSEL;
		return CFG.primary && l.indexOf(CFG.primary) >= 0 ? CFG.primary : l[0];
	}
	/* Status shown in the graphs: that of the chosen gateway, else the main status */
	function arView(data) {
		var a = data.autorate, g = gwChosen();
		return a && a.multi && a.gws && g && a.gws[g] ? a.gws[g] : a;
	}
	/* Gateway name for panel headings (only with several gateways) */
	function gwHead() {
		var g = gwChosen();
		return g ? ' <span class="label label-primary">' + esc(g) + '</span>' : '';
	}
	function renderGwSel() {
		var l = gwList(), sig = JSON.stringify([l, CFG.primary || null, GWSEL]);
		if (sig === gwSelSig) return;
		gwSelSig = sig;
		$('#scg_gwselwrap').toggle(l.length > 0);
		if (!l.length) return;
		var h = '<option value="">' + esc(t('Default route (%s)', CFG.primary || '–')) + '</option>';
		l.forEach(function(g) { h += '<option value="' + esc(g) + '">' + esc(g) + '</option>'; });
		$('#scg_gwsel').html(h).val(GWSEL && l.indexOf(GWSEL) >= 0 ? GWSEL : '');
	}
	$('#scg_gwsel').on('change', function() {
		GWSEL = $(this).val() || '';
		store('gw', GWSEL);
		gwSelSig = null;
		renderGwSel();
		if (prev) { renderCombined(prev); renderLatency(prev); applyToggles(); }
		longData = null;
		fetchLong();
	});
	/* Labels for the state of a gateway's Autorate process */
	var GWSTATE = {
		control: ['label-success', 'controlling', 'Carries traffic: Autorate controls the limiters of this gateway'],
		idle: ['label-default', 'idle', 'Online without traffic: pings run, the limits return to the base'],
		sleeping: ['label-default', 'pings sleeping', 'The line is idle; pings resume as soon as there is traffic'],
		down: ['label-danger', 'gateway down', 'pfSense reports the gateway down and it carries no traffic: limits at the base'],
		paused: ['label-info', 'paused', 'Speed test running: Autorate paused'],
		off: ['label-default', 'off', 'No Autorate process for this gateway (Autorate off for it, or the service is stopped); the limiters keep their configured bandwidth']
	};
	function gwStateLabel(st) {
		var x = GWSTATE[st] || GWSTATE.off;
		return '<span class="label ' + x[0] + '" title="' + esc(t(x[2])) + '">' + t(x[1]) + '</span>';
	}

	/* Queues by weight descending, ties in configuration order */
	function byWeight(list) {
		return list.map(function(q, i) { return [q, i]; })
			.sort(function(a, b) { return (b[0].weight - a[0].weight) || (a[1] - b[1]); })
			.map(function(x) { return x[0]; });
	}

	function esc(s) {
		return String(s).replace(/[&<>"']/g, function(c) {
			return {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c];
		});
	}
	function fmtRate(bps) {
		if (bps === null || bps === undefined || isNaN(bps)) return '–';
		var byte = $('#scg_unit').val() == 'byte';
		var v = byte ? bps / 8 : bps;
		var u = byte ? ['B/s', 'KB/s', 'MB/s', 'GB/s'] : ['bit/s', 'Kbit/s', 'Mbit/s', 'Gbit/s'];
		var i = 0;
		while (v >= 1000 && i < u.length - 1) { v /= 1000; i++; }
		return (v >= 100 || i == 0 ? v.toFixed(0) : v.toFixed(v >= 10 ? 1 : 2)) + ' ' + u[i];
	}
	/* Idle: below 5 Kbit/s (probe pings of "Latency per interface" add ~2 Kbit/s); optionally queues with flows count as in use */
	var IDLE_BPS = 5000;
	function queueIdle(q) {
		if ((q.rate || 0) >= IDLE_BPS) return false;
		return $('#scg_idlemode').val() !== 'flows' || !q.flows;
	}
	function fmtNum(n, d) {
		if (n === null || n === undefined || isNaN(n)) return '–';
		return n.toFixed(d || 0);
	}
	function bar(rate, bw) {
		if (!bw || rate === null) return '<div class="scg-bar"><span style="width:0"></span></div>';
		var pct = Math.min(100, rate / bw * 100);
		var cls = pct >= 90 ? ' scg-full' : (pct >= 70 ? ' scg-high' : '');
		return '<div class="scg-bar' + cls + '" title="' + pct.toFixed(1) + ' %"><span style="width:' + pct.toFixed(1) + '%"></span></div>';
	}
	/*
	 * Fair share per queue (test), computed like WF2Q+ distributes bandwidth
	 * (water-filling): active queues (above IDLE_BPS) split the limiter by
	 * weight; a queue that uses less than its offered share and does not drop
	 * is satisfied, keeps that offer as its tick and leaves the rest to the
	 * others; repeat. Idle queues get what they would get if they started.
	 * Returns { queue name: bit/s } or null without a bandwidth.
	 */
	function fairShares(p) {
		if (!p.bw) return null;
		var res = {}, left = p.bw, open = [];
		p.queues.forEach(function(q) { if ((q.rate || 0) >= IDLE_BPS && q.weight > 0) open.push(q); });
		for (;;) {
			var sw = 0, done = [];
			open.forEach(function(q) { sw += q.weight; });
			if (!sw) break;
			open.forEach(function(q) {
				var offer = Math.max(0, left) * q.weight / sw;
				res[q.name] = offer;
				if (!(q.dps > 0) && q.rate < offer) done.push(q);
			});
			if (!done.length) break;
			done.forEach(function(q) { left -= q.rate; open.splice(open.indexOf(q), 1); });
		}
		var sw2 = 0;
		open.forEach(function(q) { sw2 += q.weight; });
		p.queues.forEach(function(q) {
			if (res[q.name] === undefined) res[q.name] = q.weight > 0 ? Math.max(0, left) * q.weight / (sw2 + q.weight) : 0;
		});
		return res;
	}
	/* Queue bar with fair-share tick (test), colour by state */
	function qbar(q, bw, fair) {
		if (!bw || q.rate === null || fair === null) return bar(q.rate, bw);
		var pct = Math.min(100, q.rate / bw * 100), fp = Math.min(100, fair / bw * 100);
		var st = q.dps > 0 ? 'throttled' : ((q.rate || 0) < IDLE_BPS ? 'idle' : (q.rate >= 0.9 * fair ? 'share' : 'free'));
		var names = { throttled: t('Throttled'), share: t('At or above share'), free: t('Free'), idle: t('idle') };
		var tip = t('%s: rate %s, fair share %s, %s drops/s', names[st], fmtRate(q.rate), fmtRate(fair), fmtNum(q.dps, 1));
		return '<div class="scg-bar scg-q-' + st + '" title="' + esc(tip) + '"><span style="width:' + pct.toFixed(1) + '%"></span>' +
			'<i class="scg-tick" style="left:' + fp.toFixed(1) + '%"></i></div>';
	}
	/*
	 * Difference with counter reset detection: if the counter drops, the
	 * queue was recreated; at most dt seconds have passed since, so cur/dt
	 * is a lower bound instead of a gap.
	 */
	function delta(cur, old, dt) {
		if (old === undefined || old === null || dt <= 0) return null;
		if (cur < old) return cur / dt;
		return (cur - old) / dt;
	}

	function compute(data) {
		var dt = prev ? (data.t - prev.t) : 0;
		var pmap = {}, qmap = {};
		if (prev) {
			prev.pipes.forEach(function(p) {
				pmap[p.num] = p;
				p.queues.forEach(function(q) { qmap[q.num] = q; });
			});
		}
		data.pipes.forEach(function(p) {
			var op = pmap[p.num];
			p.rate = op ? delta(p.bytes, op.bytes, dt) : null;
			if (p.rate !== null) p.rate *= 8;
			p.pps = op ? delta(p.pkts, op.pkts, dt) : null;
			p.dps = op ? delta(p.drops, op.drops, dt) : null;
			var qsum = 0, qany = false;
			p.queues.forEach(function(q) {
				var oq = qmap[q.num] || (prev ? { bytes: 0, pkts: 0, drops: 0 } : null);
				q.rate = oq ? delta(q.bytes, oq.bytes, dt) : null;
				if (q.rate !== null) { q.rate *= 8; qsum += q.rate; qany = true; }
				q.pps = oq ? delta(q.pkts, oq.pkts, dt) : null;
				q.dps = oq ? delta(q.drops, oq.drops, dt) : null;
			});
			/* Scheduler counters may restart when idle: at least the sum of the queues */
			if (qany && (p.rate === null || qsum > p.rate)) p.rate = qsum;
		});
		/* Interfaces: download/upload as seen from the internet */
		var dti = prev ? (data.t - prev.t) : 0, old = {};
		if (prev && prev.ifaces) prev.ifaces.forEach(function(i) { old[i.if] = i; });
		(data.ifaces || []).forEach(function(i) {
			var o = old[i.if];
			var rin = o ? delta(i.in, o.in, dti) : null, rout = o ? delta(i.out, o.out, dti) : null;
			if (rin !== null) rin *= 8;
			if (rout !== null) rout *= 8;
			/* WAN and VPN: in = download. Internal: out = download to the clients */
			var ext = (i.kind === 'wan' || i.kind === 'vpn');
			i.down = ext ? rin : rout;
			i.up = ext ? rout : rin;
		});
	}

	function arBadge(data, name) {
		if (!data.autorate) return '';
		var b = '', list = data.autorate.multi && data.autorate.gws ? $.map(data.autorate.gws, function(v) { return [v]; }) : [data.autorate];
		list.forEach(function(a) {
			$.each(a.dirs || {}, function(d, x) {
				if (x.pipe === name) b = ' <span class="label label-info" title="' + esc(t('Bandwidth is controlled by Autorate')) + '">Autorate</span>';
			});
		});
		return b;
	}

	/* Queue name D_<tag>_<class> (one limiter per interface) or D<pair>_<tag>_<class> (queues per gateway) */
	var QNAME_RE = /^([DU])(\d*)_([A-Za-z0-9]+)_([A-Za-z0-9]+)$/;
	function parseQname(name) {
		var m = QNAME_RE.exec(name);
		return m ? { dir: m[1], pair: m[2] === '' ? null : parseInt(m[2], 10), tag: m[3], cls: m[4] } : null;
	}
	/* Queues per gateway: gateways of the limiter's pair and whether it carries the default route */
	function gwBadge(name) {
		var g = CFG.mode === 'gateway' && CFG.pipes ? CFG.pipes[name] : null;
		if (!g) return '';
		/* Several gateways at once: state of the Autorate process of this pair */
		if (g.state !== undefined) return ' <small>' + esc(g.gws.join(', ')) + '</small> ' + gwStateLabel(g.state);
		return ' <small>' + esc(g.gws.join(', ')) + '</small> ' + (g.active ?
			'<span class="label label-success" title="' + esc(t('This pair carries the current default route (active gateway or active member of the gateway group)')) + '">' + t('active') + '</span>' :
			'<span class="label label-default" title="' + esc(t('Standby: keeps its configured bandwidth until its gateway becomes active')) + '">' + t('standby') + '</span>');
	}

	function renderPipes(data) {
		var hide = $('#scg_hideidle').prop('checked');
		var h = '';
		/* Queues mit gesetztem AQM-Flag, aber ohne AQM im Kernel (laufen als Tail Drop) */
		var noAqm = 0;
		data.pipes.forEach(function(p) { p.queues.forEach(function(q) { if (q.aqm === 'missing') noAqm++; }); });
		$('#scg_aqmcount').text(noAqm);
		$('#scg_aqmwarn').toggle(noAqm > 0);
		/* Issue #50: pf hat den letzten Regelsatz abgelehnt */
		var fe = data.filtererr;
		$('#scg_filtererr').toggle(!!fe).html(fe ? esc(t('pfSense could not load the firewall rules (%s), so the firewall keeps running the previous rules and generated rules may not be active. Fix the cause, then click "Generate / Update". pfSense reports: %s', new Date(fe.t * 1000).toLocaleString(), fe.text)) : '');
		data.pipes.forEach(function(p) {
			var fair = fairShares(p);
			h += '<div class="panel panel-default" data-scg-sec="pipe_' + esc(p.name) + '"><div class="panel-heading"><h2 class="panel-title">' +
				esc(p.name) + gwBadge(p.name) + arBadge(data, p.name) + ' <small>' + (p.bw ? fmtRate(p.bw) : t('unlimited')) + (p.type ? ' &middot; ' + esc(p.type) : '') +
				(p.loaded ? '' : ' &middot; <span class="scg-hot">' + t('not loaded') + '</span>') + '</small>' +
				'<span class="pull-right">' + fmtRate(p.rate) + ' &nbsp; ' + (p.dps ? '<span class="scg-hot">' + fmtNum(p.dps, 1) + ' Drops/s</span> &nbsp; ' : '') +
				t('Drops total') + ' ' + fmtNum(p.drops) + '</span></h2></div>';
			h += '<div class="panel-body" style="padding-bottom:0">' + bar(p.rate, p.bw) + '</div>';
			if (p.queues.length) {
				h += '<div class="table-responsive panel-body"><table class="table table-condensed table-hover" style="margin-bottom:0"><thead><tr>' +
					'<th>Queue</th><th>' + t('Description') + '</th><th class="scg-num">' + t('Weight') + '</th><th class="scg-num">Flows</th>' +
					'<th class="scg-num">Rate</th><th style="width:30%" title="' + esc(t('Tick = fair share: what the queue can get if it wants more. Like WF2Q+, queues that use less than their share and do not drop leave the rest to the others, split by weight. Red = drops now, orange = at or above its share, green = below, grey = idle.')) + '">' +
					t('Share of limiter') + ' <span class="label label-info">' + t('test') + '</span></th><th class="scg-num">' + t('Packets/s') + '</th>' +
					'<th class="scg-num">Drops/s</th><th class="scg-num">Drops</th></tr></thead><tbody>';
				byWeight(p.queues).forEach(function(q) {
					var idle = queueIdle(q);
					if (hide && idle) return;
					var na = q.aqm === 'missing' ? ' <span class="label label-warning" title="' + esc(t('AQM is configured but not active in the kernel; the queue runs as tail drop.')) + '">' + t('no AQM') + '</span>' : '';
					h += '<tr class="' + (idle ? 'scg-idle' : '') + '"><td>' + esc(q.name) + na + '</td><td><small>' + esc(q.descr) + '</small></td>' +
						'<td class="scg-num">' + q.weight + '</td><td class="scg-num">' + q.flows + '</td>' +
						'<td class="scg-num">' + fmtRate(q.rate) + '</td><td>' + qbar(q, p.bw, fair ? fair[q.name] : null) + '</td>' +
						'<td class="scg-num">' + fmtNum(q.pps) + '</td>' +
						'<td class="scg-num' + (q.dps ? ' scg-hot' : '') + '">' + fmtNum(q.dps, 1) + '</td>' +
						'<td class="scg-num">' + fmtNum(q.drops) + '</td></tr>';
				});
				h += '</tbody></table></div>';
			}
			h += '</div>';
		});
		if (!data.pipes.length) {
			h = '<div class="panel panel-default"><div class="panel-body">' + t('No limiters configured.') + '</div></div>';
		}
		$('#scg_pipes').html(h);
	}

	/*
	 * Matrix tag x class for queues named D_<tag>_<class> / U_<tag>_<class>;
	 * with queues per gateway (D<pair>_<tag>_<class>) the rates of all pairs are summed.
	 */
	function renderMatrix(data) {
		var rows = {}, cols = {}, n = 0;
		data.pipes.forEach(function(p) {
			p.queues.forEach(function(q) {
				var m = parseQname(q.name);
				if (!m) return;
				n++;
				rows[m.tag] = rows[m.tag] || {};
				var cell = rows[m.tag][m.cls] = rows[m.tag][m.cls] || { wD: [], wU: [] };
				if (q.rate !== null && q.rate !== undefined) cell[m.dir] = (cell[m.dir] || 0) + q.rate;
				else if (cell[m.dir] === undefined) cell[m.dir] = null;
				cell['w' + m.dir].push(q.weight);
				cols[m.cls] = true;
			});
		});
		if (n == 0) { $('#scg_matrix').html(''); return; }
		var head = '<div class="panel panel-default" data-scg-sec="matrix"><div class="panel-heading"><h2 class="panel-title">' + t('Classes per interface') + ' ' +
			'<small>&darr; Download &middot; &uarr; Upload</small></h2></div>';
		var cl = Object.keys(cols).sort(function(a, b) {
			var ia = CLASS_ORDER.indexOf(a), ib = CLASS_ORDER.indexOf(b);
			if (ia < 0) ia = 99;
			if (ib < 0) ib = 99;
			return ia - ib || a.localeCompare(b);
		});
		var h = head + '<div class="table-responsive panel-body">' +
			'<table class="table table-condensed scg-matrix" style="margin-bottom:0"><thead><tr><th>' + t('Tag') + '</th><th>' + t('Priority') + '</th>';
		cl.forEach(function(c) { h += '<th>' + esc(c) + '</th>'; });
		h += '<th>' + t('Total') + '</th></tr></thead><tbody>';
		/* Interfaces by priority factor descending, unknown last */
		Object.keys(rows).sort(function(a, b) {
			var fa = FACTORS[a], fb = FACTORS[b];
			if (fa === undefined) fa = -1;
			if (fb === undefined) fb = -1;
			return (fb - fa) || a.localeCompare(b);
		}).forEach(function(tag) {
			var sd = 0, su = 0;
			/* Gespeicherte Prioritaet; Hinweis, wenn die laufenden Queue-Gewichte noch nicht dazu passen */
			var pc = FACTORS[tag] !== undefined ? FACTORS[tag].toFixed(2) : '–';
			if (FACTORS[tag] === undefined) {
				pc += ' <span class="label label-default" title="' + esc(t('These queues exist, but the interface is not enabled in the Class Generator.')) + '">' + t('not in settings') + '</span>';
			} else if (EW[tag]) {
				var stale = Object.keys(rows[tag]).some(function(c) {
					var e = EW[tag][c], cell = rows[tag][c];
					return e !== undefined && cell.wD.concat(cell.wU).some(function(w) { return w != e; });
				});
				if (stale) pc += ' <span class="label label-warning" title="' + esc(t('The saved priority or class weights differ from the running queues. Click "Generate / Update" in the Class Generator to apply them.')) + '">' + t('not applied') + '</span>';
			}
			h += '<tr><td><b>' + esc(tag) + '</b></td><td>' + pc + '</td>';
			cl.forEach(function(c) {
				var cell = rows[tag][c] || {};
				var d = cell.D, u = cell.U;
				if (d) sd += d;
				if (u) su += u;
				var idle = (d || 0) < IDLE_BPS && (u || 0) < IDLE_BPS;
				h += '<td class="' + (idle ? 'scg-idle' : '') + '"><span class="scg-dir">&darr;</span> ' + fmtRate(d === undefined ? null : d) +
					'<br><span class="scg-dir">&uarr;</span> ' + fmtRate(u === undefined ? null : u) + '</td>';
			});
			h += '<td><b><span class="scg-dir">&darr;</span> ' + fmtRate(prev ? sd : null) + '<br><span class="scg-dir">&uarr;</span> ' + fmtRate(prev ? su : null) + '</b></td></tr>';
		});
		h += '</tbody></table></div></div>';
		$('#scg_matrix').html(h);
	}

	/* Autorate: history from the service (last 300 s); browser history only as fallback for older services */
	function sparkPath(vals, max, w, h, close) {
		if (!vals.length || !max) return '';
		var step = w / Math.max(1, 299), x0 = w - (vals.length - 1) * step;
		var pts = vals.map(function(v, i) {
			return (x0 + i * step).toFixed(1) + ',' + (h - Math.min(1, v / max) * (h - 2) - 1).toFixed(1);
		});
		var d = 'M' + pts.join(' L');
		if (close) d += ' L' + (x0 + (vals.length - 1) * step).toFixed(1) + ',' + h + ' L' + x0.toFixed(1) + ',' + h + ' Z';
		return d;
	}
	function sourceText(src) {
		if (!src) return '';
		if (src.kind === 'iface') return 'Interface ' + src.descr + ' (' + src.real + ')';
		return t('limiter counters');
	}
	/*
	 * Latenz: Verlauf der letzten 120 s aus dem Dienst. Band = min..max je
	 * Sekunde (breites Band = starke Schwankung), Linie = Mittel, gruen
	 * gestrichelt = Grundlatenz, orange = Stau-Schwelle, rote Striche unten =
	 * Paketverlust.
	 */
	function renderLatency(data) {
		var a = arView(data);
		if (gwChosen() && (!a || !a.hist || !a.hist.length)) {
			$('#scg_latency').html('<div class="panel panel-default"><div class="panel-body text-muted">' +
				t('No latency data for gateway %s right now (pings sleeping, gateway down or process starting).', esc(gwChosen())) + '</div></div>');
			return;
		}
		if (!a || !a.hist) {
			$('#scg_latency').html('<div class="panel panel-default"><div class="panel-body text-muted">' +
				t('Latency measurement is off. Enable it on the Autorate page (it also works without Autorate control).') + '</div></div>');
			return;
		}
		var hs = a.hist.slice(-120), W = 600, H = 140, L = 34, B = 14, N = 120;
		var now = hs.length ? hs[hs.length - 1][0] : 0;
		var ymax = 0;
		hs.forEach(function(r) { if (r[3] !== null && r[3] > ymax) ymax = r[3]; if (r[6] !== null && r[6] + a.threshold > ymax) ymax = r[6] + a.threshold; });
		ymax = Math.max(50, ymax * 1.1);
		/* Achse in runden Schritten */
		var steps = [10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 5000], st = steps[steps.length - 1];
		for (var k = 0; k < steps.length; k++) if (ymax / steps[k] <= 5) { st = steps[k]; break; }
		ymax = Math.ceil(ymax / st) * st;
		function X(ts) { return L + (W - L) * (1 - (now - ts) / (N - 1)); }
		function Y(v) { return (H - B) - Math.min(1, v / ymax) * (H - B - 4); }
		var up = [], dn = [], avg = [], base = [], thr = [], loss = '';
		hs.forEach(function(r) {
			var x = X(r[0]).toFixed(1);
			if (r[1] !== null) { up.push(x + ',' + Y(r[3]).toFixed(1)); dn.unshift(x + ',' + Y(r[1]).toFixed(1)); avg.push(x + ',' + Y(r[2]).toFixed(1)); }
			if (r[6] !== null) { base.push(x + ',' + Y(r[6]).toFixed(1)); thr.push(x + ',' + Y(r[6] + a.threshold).toFixed(1)); }
			if (r[5]) loss += '<rect class="loss" x="' + (X(r[0]) - 1.5).toFixed(1) + '" y="' + (H - B + 2) + '" width="3" height="' + (Math.min(10, 2 + r[5] * 2)) + '"/>';
		});
		var grid = '';
		for (var v = 0; v <= ymax; v += st) grid += '<line x1="' + L + '" x2="' + W + '" y1="' + Y(v).toFixed(1) + '" y2="' + Y(v).toFixed(1) + '" stroke="#888" stroke-opacity=".2"/>' +
			'<text x="' + (L - 4) + '" y="' + (Y(v) + 3).toFixed(1) + '" text-anchor="end">' + v + '</text>';
		grid += '<text x="' + L + '" y="' + (H - 1) + '">-120 s</text><text x="' + W + '" y="' + (H - 1) + '" text-anchor="end">' + t('now') + '</text>';
		var svg = '<svg class="scg-lat" viewBox="0 0 ' + W + ' ' + H + '" preserveAspectRatio="none">' + grid +
			(up.length ? '<path class="band" d="M' + up.concat(dn).join(' L') + ' Z"/>' : '') +
			(thr.length ? '<path class="thr" d="M' + thr.join(' L') + '"/>' : '') +
			(base.length ? '<path class="base" d="M' + base.join(' L') + '"/>' : '') +
			(avg.length ? '<path class="avg" d="M' + avg.join(' L') + '"/>' : '') + loss + '</svg>';
		var s = a.stats || {};
		function kpi(label, v, unit, hot) {
			return '<span class="scg-kpi">' + label + ' <b' + (hot ? ' class="scg-hot"' : '') + '>' + (v === null || v === undefined ? '–' : v + unit) + '</b></span>';
		}
		var baseAvg = hs.length && hs[hs.length - 1][6] !== null ? hs[hs.length - 1][6] : null;
		var hotAvg = baseAvg !== null && s.avg !== null && s.avg > baseAvg + a.threshold;
		var refl = '';
		/* ICMP timestamp: echo targets are only reference/fallback while reflectors answer */
		var tsUse = a.pingmode === 'ts' && a.tsactive;
		function owd(v) { return v === null || v === undefined ? '–' : (v >= 0 ? '+' : '') + v; }
		$.each(a.refl || {}, function(ip, r) {
			var hot = r.delta !== null && r.delta > a.threshold;
			var ref = tsUse && r.role === 'ref';
			refl += '<span class="scg-kpi"><small' + (hot && !ref ? ' class="scg-hot"' : (ref ? ' class="text-muted"' : '')) + '>' + esc(ip) + ': ' + (r.rtt === null ? '–' : r.rtt + ' ms') +
				' (' + t('Base') + ' ' + (r.baseline === null ? '–' : r.baseline) + ')' +
				(r.up !== null && r.up !== undefined ? ' &uarr;' + owd(r.up) + ' &darr;' + owd(r.down) : '') +
				(ref ? ' &middot; ' + t('reference') : '') + (r.lost ? ' &middot; ' + t('%s lost', r.lost) : '') + '</small></span>';
		});
		/* Loss since service start per target: Autorate pings vs. latency probes (same targets, but through the queues) */
		function lossPct(c) { return c && c[0] > 20 ? Math.round(1000 * Math.max(0, c[0] - c[1]) / c[0]) / 10 : null; }
		var pc = a.pcount || {}, own = '', prb = [0, 0];
		$.each(pc, function(ip, k) {
			var l = lossPct(k[0]);
			if (l !== null) own += (own ? ', ' : '') + esc(ip) + ' ' + l + ' %';
			if (k[1]) { prb[0] += k[1][0]; prb[1] += k[1][1]; }
		});
		var prbLoss = lossPct(prb);
		if (own || prbLoss !== null) {
			refl += '<div class="text-muted"><small>' + t('Loss since service start') + ' &ndash; ' + t('Autorate pings:') + ' ' + (own || '–') +
				(prbLoss !== null ? ' &middot; ' + t('latency probes (all targets):') + ' ' + prbLoss + ' %' : '') + '</small></div>';
		}
		var bd = a.bloatdir;
		var dirTxt = bd ? (bd.up && bd.down ? t('both directions') : (bd.up ? 'Upload' : (bd.down ? 'Download' : t('direction unclear')))) : '';
		var title = t('Latency') + gwHead() + ' ' + (a.paused ? '<span class="label label-info">' + t('Speed test running &ndash; Autorate paused') + '</span>' :
			(a.blind ? '<span class="label label-warning" title="' + t('No ping target answers. Without measurements Autorate cannot detect congestion: the limits stay at the value for a quiet line and are not raised under load.') + '">' + t('No ping answers &ndash; limits not raised') + '</span>' : a.bloat ? '<span class="label label-danger">' + t('Congestion detected') + (dirTxt ? ': ' + dirTxt + (a.dirheld ? ' (' + t('held') + ')' : '') : '') + '</span>' : '<span class="label label-success">' + t('Line clear') + '</span>')) +
			' <small>Pinger ' + esc(a.mode) + (a.pingmode === 'ts' ? ' &middot; ' + (tsUse ? t('ICMP timestamp') : t('ICMP timestamp: no reflector answers, echo in use')) : '') +
			' &middot; ' + t('Threshold') + ' +' + a.threshold + ' ms' + (a.control ? '' : ' &middot; ' + t('measuring only, Autorate control is off')) + '</small>';
		$('#scg_latency').html('<div class="panel panel-default" data-scg-sec="latency"><div class="panel-heading"><h2 class="panel-title">' + title + '</h2></div><div class="panel-body">' +
			'<div>' + t('Last 10 s:') + ' ' + kpi(t('average'), s.avg, ' ms', hotAvg) + kpi('P95', s.p95, ' ms', baseAvg !== null && s.p95 > baseAvg + a.threshold) +
			kpi('Min/Max', s.min === null ? null : s.min + ' / ' + s.max, ' ms') + kpi('Jitter', s.jitter, ' ms', s.jitter > a.threshold / 2) +
			kpi(t('Loss'), s.loss, ' %', s.loss > 0) +
			(s.up !== null && s.up !== undefined ? kpi(t('Upload delay'), owd(s.up), ' ms', s.up > a.threshold / 2) + kpi(t('Download delay'), owd(s.down), ' ms', s.down > a.threshold / 2) : '') +
			'</div>' + svg +
			'<div class="scg-legend"><span><i style="background:rgba(255,92,92,.5);height:8px"></i>' + t('Min&ndash;max per second (wide = fluctuating)') + '</span>' +
			'<span><i style="background:#ff5c5c"></i>' + t('average') + '</span><span><i style="background:#2f9e75"></i>' + t('Base latency') + '</span>' +
			'<span><i style="background:#d89b2b"></i>' + t('Congestion threshold') + '</span><span><i style="background:#ff5c5c;height:8px;width:3px"></i>' + t('Loss') + '</span></div>' +
			'<div style="margin-top:4px">' + refl + '</div></div></div>');
	}

	/*
	 * Kombinierter Graph (Test): Latenz (links, ms) und Durchsatz/Limit je
	 * Richtung (rechts, % des Autorate-Maximums) ueber die letzten 300 s.
	 * Download und Upload liegen in Mbit/s weit auseinander, deshalb in %.
	 * Tooltip zeigt die echten Werte.
	 */
	var combHover = null;
	function renderCombined(data) {
		var a = arView(data);
		if (!a || !a.hist || !a.hist.length) { $('#scg_combined').html(''); return; }
		var W = 900, H = 240, L = 36, R = 40, T = 8, B = 16, N = 300;
		var hs = a.hist, rh = a.rhist || {}, dirs = a.dirs || {};
		var now = hs[hs.length - 1][0];
		['down', 'up'].forEach(function(d) { if (rh[d] && rh[d].length) now = Math.max(now, rh[d][rh[d].length - 1][0]); });
		var t0 = now - N + 1;
		var ymax = 0;
		hs.forEach(function(r) { if (r[0] >= t0 && r[3] !== null && r[3] > ymax) ymax = r[3]; if (r[6] !== null && r[6] + a.threshold > ymax) ymax = r[6] + a.threshold; });
		ymax = Math.max(50, ymax * 1.1);
		var steps = [10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 5000], st = steps[steps.length - 1];
		for (var k = 0; k < steps.length; k++) if (ymax / steps[k] <= 5) { st = steps[k]; break; }
		ymax = Math.ceil(ymax / st) * st;
		function X(ts) { return L + (W - L - R) * (ts - t0) / (N - 1); }
		function Y(v) { return (H - B) - Math.min(1, v / ymax) * (H - B - T); }
		function P(pct) { return (H - B) - Math.min(1.05, Math.max(0, pct)) * (H - B - T) / 1.05; }
		var g = '';
		for (var v = 0; v <= ymax; v += st) {
			g += '<line x1="' + L + '" x2="' + (W - R) + '" y1="' + Y(v).toFixed(1) + '" y2="' + Y(v).toFixed(1) + '" stroke="#888" stroke-opacity=".18"/>' +
				'<text x="' + (L - 4) + '" y="' + (Y(v) + 3).toFixed(1) + '" text-anchor="end">' + v + '</text>';
		}
		[0, 0.25, 0.5, 0.75, 1].forEach(function(p) {
			g += '<text x="' + (W - R + 4) + '" y="' + (P(p) + 3).toFixed(1) + '">' + (p * 100) + '%</text>';
		});
		g += '<text x="' + L + '" y="' + (H - 3) + '">-5 min</text><text x="' + ((L + W - R) / 2) + '" y="' + (H - 3) + '" text-anchor="middle">-2.5 min</text>' +
			'<text x="' + (W - R) + '" y="' + (H - 3) + '" text-anchor="end">' + t('now') + '</text>';
		/* Durchsatz: Luecken (Dienst neu gestartet) bleiben Luecken */
		function path(arr, idx, max, close) {
			var segs = [], seg = null, prev = null;
			arr.forEach(function(r) {
				if (r[0] < t0) return;
				if (prev === null || r[0] - prev > 3) { seg = []; segs.push(seg); }
				seg.push([X(r[0]).toFixed(1), P(r[idx] / max).toFixed(1)]);
				prev = r[0];
			});
			return segs.map(function(sg) {
				var d = 'M' + sg.map(function(p) { return p[0] + ',' + p[1]; }).join(' L');
				if (close) d += ' L' + sg[sg.length - 1][0] + ',' + (H - B) + ' L' + sg[0][0] + ',' + (H - B) + ' Z';
				return d;
			}).join(' ');
		}
		var lines = '';
		if (rh.down && dirs.down) {
			var mx = dirs.down.max;
			lines += '<path class="dfill" d="' + path(rh.down, 2, mx, true) + '"/><path class="dach" d="' + path(rh.down, 2, mx, false) + '"/>' +
				'<path class="dlim" d="' + path(rh.down, 1, mx, false) + '"/>';
		}
		if (rh.up && dirs.up) {
			var mu = dirs.up.max;
			lines += '<path class="uach" d="' + path(rh.up, 2, mu, false) + '"/><path class="ulim" d="' + path(rh.up, 1, mu, false) + '"/>';
		}
		var upp = [], dnp = [], avg = '', thr = '', prevT = null;
		hs.forEach(function(r) {
			if (r[0] < t0) return;
			var x = X(r[0]).toFixed(1);
			if (r[1] !== null) {
				upp.push(x + ',' + Y(r[3]).toFixed(1)); dnp.unshift(x + ',' + Y(r[1]).toFixed(1));
				avg += (prevT === null || r[0] - prevT > 3 ? ' M' : ' L') + x + ',' + Y(r[2]).toFixed(1);
				prevT = r[0];
			}
			if (r[6] !== null) thr += (thr ? ' L' : 'M') + x + ',' + Y(r[6] + a.threshold).toFixed(1);
		});
		var svg = '<svg class="scg-comb" viewBox="0 0 ' + W + ' ' + H + '" preserveAspectRatio="none">' + g + lines +
			(upp.length ? '<path class="band" d="M' + upp.concat(dnp).join(' L') + ' Z"/>' : '') +
			(thr ? '<path class="thr" d="' + thr + '"/>' : '') + (avg ? '<path class="lat" d="' + avg + '"/>' : '') +
			'<line class="cur" x1="0" x2="0" y1="' + T + '" y2="' + (H - B) + '" style="display:none"/></svg>';
		var leg = '<div class="scg-legend">' +
			'<span><i style="background:#ff5c5c"></i>' + t('Latency (ms, left)') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#9aa4b2 0 2px,transparent 2px 4px)"></i>' + t('Congestion threshold') + '</span>' +
			'<span><i style="background:#3b8fd9"></i>' + t('Download achieved') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#3b8fd9 0 4px,transparent 4px 6px)"></i>' + t('Download limit') + '</span>' +
			'<span><i style="background:#e8892b"></i>' + t('Upload achieved') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#e8892b 0 4px,transparent 4px 6px)"></i>' + t('Upload limit') + '</span>' +
			'<span class="text-muted">' + t('Throughput in % of the Autorate maximum (right axis)') + '</span></div>';
		$('#scg_combined').html('<div class="panel panel-default" data-scg-sec="combined"><div class="panel-heading"><h2 class="panel-title">' +
			t('Latency and throughput') + gwHead() + ' <span class="label label-info">' + t('test') + '</span> <small>' + t('last 5 minutes') + '</small></h2></div>' +
			'<div class="panel-body"><div class="scg-comb-wrap">' + svg + '<div class="scg-comb-tip" style="display:none"></div></div>' + leg + '</div></div>');

		/* Tooltip: echte Werte zur Sekunde unter dem Mauszeiger, bleibt beim Neuzeichnen stehen */
		var wrap = $('#scg_combined .scg-comb-wrap'), el = wrap.find('svg'), tip = wrap.find('.scg-comb-tip'), cur = el.find('.cur');
		function find(arr, ts) {
			var best = null, bd = 3;
			(arr || []).forEach(function(r) { var dd = Math.abs(r[0] - ts); if (dd <= bd) { bd = dd; best = r; } });
			return best;
		}
		function show(frac) {
			var ts = Math.round(t0 + (frac * W - L) / (W - L - R) * (N - 1));
			if (ts < t0 || ts > now) { tip.hide(); cur.hide(); return; }
			var x = X(ts), lr = find(hs, ts), dr = find(rh.down, ts), ur = find(rh.up, ts);
			var h = '<b>' + (now - ts == 0 ? t('now') : '-' + (now - ts) + ' s') + '</b>';
			if (lr && lr[2] !== null) h += '<br>' + t('Latency') + ': <b>' + lr[2] + ' ms</b> <small>(' + lr[1] + '&ndash;' + lr[3] + ')</small>';
			else if (lr && lr[5]) h += '<br>' + t('Latency') + ': ' + t('lost');
			if (dr) h += '<br>&darr; ' + fmtRate(dr[2] * 1000) + ' <small>/ Limit ' + fmtRate(dr[1] * 1000) + '</small>';
			if (ur) h += '<br>&uarr; ' + fmtRate(ur[2] * 1000) + ' <small>/ Limit ' + fmtRate(ur[1] * 1000) + '</small>';
			cur.attr({ x1: x, x2: x }).show();
			tip.html(h).show();
			var rect = el[0].getBoundingClientRect(), px = x / W * rect.width, tw = tip.outerWidth();
			tip.css('left', Math.max(0, Math.min(rect.width - tw, px + 12)) + 'px');
		}
		el.on('mousemove', function(e) {
			var rect = this.getBoundingClientRect();
			combHover = (e.clientX - rect.left) / rect.width;
			show(combHover);
		}).on('mouseleave', function() { combHover = null; tip.hide(); cur.hide(); });
		if (combHover !== null) show(combHover);
	}

	/*
	 * Langzeitgraph (Test): wie der kombinierte Graph, aber aus den
	 * Minutenwerten des Dienstes ueber 1-48 h. Eigene Abfrage alle 60 s.
	 */
	var longHover = null, longData = null;
	var LONG_HOURS = [1, 2, 3, 6, 12, 24, 48];
	function longHours() {
		var h = parseInt(load('longh'), 10);
		return LONG_HOURS.indexOf(h) >= 0 ? h : 24;
	}
	var longGw = null;
	function fetchLong() {
		var req = longGw = gwChosen();
		$.ajax({ url: 'status_limiters_live.php', data: { longhist: 1, hours: longHours(), gw: req || '' }, dataType: 'json', cache: false })
			.done(function(d) { if (req === longGw) { longData = d; renderLong(); } });
	}
	function renderLong() {
		var d = longData, hours = longHours();
		var sel = '<select class="form-control input-sm" id="scg_longh" style="display:inline-block;width:auto;margin-left:8px">' +
			LONG_HOURS.map(function(h) { return '<option value="' + h + '"' + (h == hours ? ' selected' : '') + '>' + h + ' h</option>'; }).join('') + '</select>';
		var head = '<div class="panel panel-default" data-scg-sec="long"><div class="panel-heading"><h2 class="panel-title">' + t('Latency and throughput') + gwHead() +
			' <span class="label label-info">' + t('test') + '</span> <small>' + t('history') + '</small>' + sel + '</h2></div><div class="panel-body">';
		if (!d || !d.rows || !d.rows.length) {
			$('#scg_long').html(head + '<p class="text-muted">' + t('No history yet. The Autorate service records one value per minute; the first point appears after one minute.') + '</p></div></div>');
			bindLongSel();
			return;
		}
		var W = 900, H = 240, L = 36, R = 40, T = 8, B = 16;
		var t1 = d.now, t0 = t1 - hours * 3600, rows = d.rows, bucket = d.bucket || 60, thrv = d.threshold || 30;
		var ymax = 0;
		rows.forEach(function(r) {
			if (r.l && r.l[2] !== null && r.l[2] > ymax) ymax = r.l[2];
			if (r.l && r.l[6] !== null && r.l[6] + thrv > ymax) ymax = r.l[6] + thrv;
		});
		/* Maximum-Ausreisser kappen: Achse nach P95 der Minuten, nicht nach dem einen Extremwert */
		var p95s = rows.filter(function(r) { return r.l && r.l[3] !== null; }).map(function(r) { return r.l[3]; }).sort(function(a, b) { return a - b; });
		var cap = p95s.length ? p95s[Math.floor(0.98 * (p95s.length - 1))] * 1.5 : ymax;
		ymax = Math.max(50, Math.min(ymax, Math.max(cap, 50)) * 1.1);
		var steps = [10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 5000], st = steps[steps.length - 1];
		for (var k = 0; k < steps.length; k++) if (ymax / steps[k] <= 5) { st = steps[k]; break; }
		ymax = Math.ceil(ymax / st) * st;
		function X(ts) { return L + (W - L - R) * (ts - t0) / (t1 - t0); }
		function Y(v) { return (H - B) - Math.min(1, v / ymax) * (H - B - T); }
		function P(p) { return (H - B) - Math.min(1.05, Math.max(0, p)) * (H - B - T) / 1.05; }
		function hhmm(ts) { var dt = new Date(ts * 1000); return ('0' + dt.getHours()).slice(-2) + ':' + ('0' + dt.getMinutes()).slice(-2); }
		var g = '';
		for (var v = 0; v <= ymax; v += st) {
			g += '<line x1="' + L + '" x2="' + (W - R) + '" y1="' + Y(v).toFixed(1) + '" y2="' + Y(v).toFixed(1) + '" stroke="#888" stroke-opacity=".18"/>' +
				'<text x="' + (L - 4) + '" y="' + (Y(v) + 3).toFixed(1) + '" text-anchor="end">' + v + '</text>';
		}
		[0, 0.25, 0.5, 0.75, 1].forEach(function(p) { g += '<text x="' + (W - R + 4) + '" y="' + (P(p) + 3).toFixed(1) + '">' + (p * 100) + '%</text>'; });
		for (var j = 0; j <= 6; j++) {
			var ts = t0 + (t1 - t0) * j / 6;
			g += '<text x="' + X(ts).toFixed(1) + '" y="' + (H - 3) + '" text-anchor="' + (j == 0 ? 'start' : (j == 6 ? 'end' : 'middle')) + '">' + hhmm(ts) + '</text>';
		}
		var gap = bucket * 3;
		/* Linien je Groesse; Luecken (Dienst aus, pfSense neu gestartet) bleiben Luecken */
		function segs(get) {
			var out = [], sg = null, prev = null;
			rows.forEach(function(r) {
				var y = get(r);
				if (y === null || y === undefined || isNaN(y)) { prev = null; return; }
				if (prev === null || r.t - prev > gap) { sg = []; out.push(sg); }
				sg.push([X(r.t + bucket / 2).toFixed(1), y.toFixed(1)]);
				prev = r.t;
			});
			return out;
		}
		function line(get) { return segs(get).map(function(sg) { return 'M' + sg.map(function(p) { return p[0] + ',' + p[1]; }).join(' L'); }).join(' '); }
		function area(get) {
			return segs(get).map(function(sg) {
				return 'M' + sg.map(function(p) { return p[0] + ',' + p[1]; }).join(' L') + ' L' + sg[sg.length - 1][0] + ',' + (H - B) + ' L' + sg[0][0] + ',' + (H - B) + ' Z';
			}).join(' ');
		}
		function band(getHi, getLo) {
			var hi = segs(getHi), lo = segs(getLo);
			return hi.map(function(sg, i) {
				var l = (lo[i] || []).slice().reverse();
				return 'M' + sg.concat(l).map(function(p) { return p[0] + ',' + p[1]; }).join(' L') + ' Z';
			}).join(' ');
		}
		function pct(k, idx) { return function(r) { return r[k] && r.mx && r.mx[k == 'd' ? 'down' : 'up'] ? P(r[k][idx] / r.mx[k == 'd' ? 'down' : 'up']) : null; }; }
		var lat = function(i) { return function(r) { return r.l && r.l[i] !== null ? Y(r.l[i]) : null; }; };
		var pauseRects = '';
		rows.forEach(function(r) { if (r.p) pauseRects += '<rect x="' + X(r.t).toFixed(1) + '" y="' + T + '" width="' + Math.max(1, (X(r.t + bucket) - X(r.t))).toFixed(1) + '" height="' + (H - B - T) + '" fill="#5bc0de" fill-opacity=".12"/>'; });
		var loss = '';
		rows.forEach(function(r) { if (r.l && r.l[4]) loss += '<rect x="' + (X(r.t + bucket / 2) - 1).toFixed(1) + '" y="' + (H - B - 8) + '" width="2" height="8" fill="#ff5c5c"/>'; });
		var svg = '<svg class="scg-comb" viewBox="0 0 ' + W + ' ' + H + '" preserveAspectRatio="none">' + g + pauseRects +
			'<path class="dfill" d="' + area(pct('d', 1)) + '"/><path class="dach" d="' + line(pct('d', 1)) + '"/><path class="dlim" d="' + line(pct('d', 0)) + '"/>' +
			'<path class="uach" d="' + line(pct('u', 1)) + '"/><path class="ulim" d="' + line(pct('u', 0)) + '"/>' +
			'<path class="band" d="' + band(lat(3), lat(0)) + '"/>' +
			'<path class="thr" d="' + line(function(r) { return r.l && r.l[6] !== null ? Y(r.l[6] + thrv) : null; }) + '"/>' +
			'<path class="lat" d="' + line(lat(1)) + '"/>' + loss +
			'<line class="cur" x1="0" x2="0" y1="' + T + '" y2="' + (H - B) + '" style="display:none"/></svg>';
		var leg = '<div class="scg-legend">' +
			'<span><i style="background:#ff5c5c"></i>' + t('Latency average (ms, left)') + '</span>' +
			'<span><i style="background:rgba(255,92,92,.4);height:8px"></i>' + t('min to P95') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#9aa4b2 0 2px,transparent 2px 4px)"></i>' + t('Congestion threshold') + '</span>' +
			'<span><i style="background:#3b8fd9"></i>' + t('Download achieved') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#3b8fd9 0 4px,transparent 4px 6px)"></i>' + t('Download limit') + '</span>' +
			'<span><i style="background:#e8892b"></i>' + t('Upload achieved') + '</span>' +
			'<span><i style="background:repeating-linear-gradient(90deg,#e8892b 0 4px,transparent 4px 6px)"></i>' + t('Upload limit') + '</span>' +
			'<span><i style="background:rgba(91,192,222,.4);height:8px"></i>' + t('Speed test (Autorate paused)') + '</span>' +
			'<span class="text-muted">' + (bucket == 60 ? t('1 point per minute') : t('1 point per %s minutes', bucket / 60)) + ' &middot; ' +
			t('Throughput in % of the Autorate maximum (right axis)') + '</span></div>';
		$('#scg_long').html(head + '<div class="scg-comb-wrap">' + svg + '<div class="scg-comb-tip" style="display:none"></div></div>' + leg + '</div></div>');
		bindLongSel();

		var wrap = $('#scg_long .scg-comb-wrap'), el = wrap.find('svg'), tip = wrap.find('.scg-comb-tip'), cur = el.find('.cur');
		function show(frac) {
			var ts = t0 + (frac * W - L) / (W - L - R) * (t1 - t0), best = null, bd = bucket * 1.5;
			rows.forEach(function(r) { var dd = Math.abs(r.t + bucket / 2 - ts); if (dd < bd) { bd = dd; best = r; } });
			if (!best) { tip.hide(); cur.hide(); return; }
			var x = X(best.t + bucket / 2);
			var h = '<b>' + hhmm(best.t) + (bucket > 60 ? '&ndash;' + hhmm(best.t + bucket) : '') + '</b>' + (best.p ? ' <small>(' + t('speed test') + ')</small>' : '');
			if (best.l && best.l[1] !== null) h += '<br>' + t('Latency') + ': <b>' + best.l[1] + ' ms</b> <small>(' + best.l[0] + '&ndash;' + best.l[2] + ', P95 ' + best.l[3] + ')</small>';
			if (best.l && best.l[4]) h += '<br><span class="scg-hot">' + t('%s lost', best.l[4]) + '</span>';
			if (best.d) h += '<br>&darr; ' + fmtRate(best.d[1] * 1000) + ' <small>(max ' + fmtRate(best.d[2] * 1000) + ') / Limit ' + fmtRate(best.d[0] * 1000) + '</small>';
			if (best.u) h += '<br>&uarr; ' + fmtRate(best.u[1] * 1000) + ' <small>(max ' + fmtRate(best.u[2] * 1000) + ') / Limit ' + fmtRate(best.u[0] * 1000) + '</small>';
			cur.attr({ x1: x, x2: x }).show();
			tip.html(h).show();
			var rect = el[0].getBoundingClientRect(), px = x / W * rect.width, tw = tip.outerWidth();
			tip.css('left', Math.max(0, Math.min(rect.width - tw, px + 12)) + 'px');
		}
		el.on('mousemove', function(e) {
			var rect = this.getBoundingClientRect();
			longHover = (e.clientX - rect.left) / rect.width;
			show(longHover);
		}).on('mouseleave', function() { longHover = null; tip.hide(); cur.hide(); });
		if (longHover !== null) show(longHover);
	}
	function bindLongSel() {
		$('#scg_longh').on('change', function() { store('longh', this.value); longData = null; fetchLong(); });
		applyToggles();
	}

	/*
	 * Latenz je Interface: Pings der pfSense mit eigenem DSCP-Wert je Interface,
	 * die eine Match-Regel auf dem WAN in die gewaehlte Queue des Interfaces legt
	 * (Klasse im Class Generator, Standard: interaktive Klasse).
	 * WAN-Zeile = dieselben Ziele ohne Queue (die Leitung selbst). Wartezeit in
	 * der Queue = Interface-Latenz minus WAN-Referenz.
	 */
	var IFLAT_HOT = 25;
	function renderIfLat(data) {
		var a = data.autorate;
		/*
		 * Abschnitte: ein Prozess (ein Abschnitt) oder Modus "gateway" (Issue #24):
		 * je Gateway-Prozess mit Messwerten ein Abschnitt, das Gateway mit der
		 * Standardroute zuerst.
		 */
		var secs = [];
		if (a && a.multi && a.gws) {
			Object.keys(a.gws).sort(function(x, y) {
				return (x === a.primary ? -1 : (y === a.primary ? 1 : x.localeCompare(y)));
			}).forEach(function(g) {
				var st = a.gws[g];
				if (st && st.iflat && st.iflat.length) secs.push({ gw: g, st: st, primary: g === a.primary });
			});
		} else if (a && a.iflat && a.iflat.length) {
			secs.push({ gw: null, st: a, primary: true });
		}
		if (!secs.length) {
			$('#scg_iflat').html(a && CFG.latprobe ? '<div class="panel panel-default"><div class="panel-body text-muted">' +
				t('Latency per interface: no probe rules are active yet. Click "Generate / Update" in the Class Generator.') + '</div></div>' : '');
			return;
		}
		var cls = secs[0].st.iflat_class || '';
		/* Gewicht der gemessenen Queue aus den laufenden Queues, sonst erwartetes Gewicht */
		var wq = {};
		data.pipes.forEach(function(p) {
			p.queues.forEach(function(q) {
				var m = parseQname(q.name);
				if (m && (m.dir === 'D' || wq[m.tag + '|' + m.cls] === undefined)) wq[m.tag + '|' + m.cls] = q.weight;
			});
		});
		var N = 120, now = 0, rows = [];
		secs.forEach(function(sec) {
			var st = sec.st;
			if (sec.gw !== null) {
				rows.push({ head: true, gw: sec.gw, primary: sec.primary });
			}
			var wanHist = (st.hist || []).slice(-N).map(function(r) { return [r[0], r[2]]; });
			if (wanHist.length && wanHist[wanHist.length - 1][0] > now) now = wanHist[wanHist.length - 1][0];
			var ws = st.stats || {};
			/* ICMP timestamp: the probes ping the echo targets, so the reference row shows those */
			var rs = st.refstats || ws;
			rows.push({ ref: true, name: sec.gw !== null ? sec.gw : 'WAN', sub: t('reference, no queue'), weight: null, avg: rs.avg, p95: rs.p95, loss: rs.loss, hist: wanHist });
			var list = st.iflat.map(function(c) {
				var cs = c.stats || {};
				c.hist.forEach(function(r) { if (r[0] > now) now = r[0]; });
				var cc = c['class'] || cls;
				var w = wq[c.tag + '|' + cc] !== undefined ? wq[c.tag + '|' + cc] : (EW[c.tag] ? EW[c.tag][cc] : undefined);
				return { ref: false, tag: c.tag, name: CFG.ifdescr[c.tag] || c.tag, sub: esc(c.tag) + ' &middot; DSCP ' + c.tos, weight: w === undefined ? null : w,
					avg: cs.avg, p95: cs.p95, loss: cs.loss, n: cs.n, refAvg: c.ref ? c.ref.avg : ws.avg, hist: c.hist.map(function(r) { return [r[0], r[1]]; }) };
			});
			list.sort(function(x, y) { return ((y.weight || 0) - (x.weight || 0)) || x.name.localeCompare(y.name); });
			rows = rows.concat(list);
		});
		/* Gemeinsame Skala fuer Balken und Verlaeufe, damit die Zeilen vergleichbar sind */
		var smax = 0, hmax = 0;
		rows.forEach(function(r) {
			if (r.head) return;
			if (r.p95 !== null && r.p95 !== undefined && r.p95 > smax) smax = r.p95;
			if (r.avg !== null && r.avg !== undefined && r.avg > smax) smax = r.avg;
			r.hist.forEach(function(h) { if (h[1] !== null && h[1] > hmax) hmax = h[1]; });
		});
		smax = Math.max(20, smax * 1.1);
		hmax = Math.max(20, hmax * 1.1);
		function spark(hist) {
			var W = 120, H = 24, d = '', last = null;
			hist.forEach(function(h) {
				if (h[0] <= now - N || h[1] === null) { last = null; return; }
				var x = (W * (1 - (now - h[0]) / (N - 1))).toFixed(1), y = (H - 1 - Math.min(1, h[1] / hmax) * (H - 2)).toFixed(1);
				d += (last === null || h[0] - last > 2 ? ' M' : ' L') + x + ',' + y;
				last = h[0];
			});
			return '<svg class="scg-ispark" viewBox="0 0 120 24" preserveAspectRatio="none">' + (d ? '<path d="' + d + '"/>' : '') + '</svg>';
		}
		function ms(v) { return v === null || v === undefined ? '–' : v.toFixed(1); }
		var h = '<div class="panel panel-default" data-scg-sec="iflat"><div class="panel-heading"><h2 class="panel-title">' + t('Latency per interface') +
			' <small>' + t('pings through the %s queue of each interface, last 10 s', esc(cls)) + '</small></h2></div>' +
			'<div class="table-responsive panel-body"><table class="table table-condensed scg-ilat" style="margin-bottom:0"><thead><tr>' +
			'<th>Interface</th><th class="scg-num">' + t('Weight') + '</th><th style="width:30%">' + t('Latency') + '</th>' +
			'<th class="scg-num">' + t('Avg ms') + '</th><th class="scg-num">P95 ms</th><th class="scg-num">' + t('Queue delay') + '</th>' +
			'<th>' + t('Last 2 min') + '</th></tr></thead><tbody>';
		rows.forEach(function(r) {
			if (r.head) {
				h += '<tr class="scg-group"><td colspan="7">' + esc(r.gw) + ' <small class="text-muted">' +
					(r.primary ? t('default route: all interfaces') : t('only interfaces with traffic through this gateway in the last 5 min')) + '</small></td></tr>';
				return;
			}
			var pa = r.avg === null || r.avg === undefined ? 0 : Math.min(100, r.avg / smax * 100);
			var pp = r.p95 === null || r.p95 === undefined ? 0 : Math.min(100, r.p95 / smax * 100);
			var qd = '–', hot = false;
			if (!r.ref) {
				/* Referenz ueber denselben Zeitraum wie die Proben des Interfaces */
				if (r.avg !== null && r.avg !== undefined && r.refAvg !== null && r.refAvg !== undefined) {
					var dv = r.avg - r.refAvg;
					hot = dv > IFLAT_HOT;
					qd = (dv >= 0 ? '+' : '') + dv.toFixed(1) + ' ms';
				}
			} else {
				qd = '<small class="text-muted">' + t('reference') + '</small>';
			}
			var loss = r.loss ? ' <small class="' + (r.loss >= 5 ? 'scg-hot' : 'text-muted') + '">' + t('Loss') + ' ' + r.loss + ' %' + '</small>' : '';
			var wb = r.weight === null ? '<span class="text-muted">–</span>' : '<span class="label label-default">' + r.weight + '</span>';
			h += '<tr class="' + (r.ref ? 'scg-ref' : '') + '"><td><b>' + esc(r.name) + '</b> <small class="text-muted">' + (r.ref ? esc(r.sub) : r.sub) + '</small></td>' +
				'<td class="scg-num">' + wb + '</td>' +
				'<td><div class="scg-lbar" title="' + esc(t('solid = average, light = P95')) + '"><span class="p95" style="width:' + pp.toFixed(1) + '%"></span>' +
				'<span class="avg" style="width:' + pa.toFixed(1) + '%"></span></div></td>' +
				'<td class="scg-num">' + ms(r.avg) + loss + '</td><td class="scg-num">' + ms(r.p95) + '</td>' +
				'<td class="scg-num' + (hot ? ' scg-hot' : '') + '">' + qd + '</td><td>' + spark(r.hist) + '</td></tr>';
		});
		h += '</tbody></table><p class="help-block" style="margin:6px 0 0">' +
			t('Queue delay = latency of the interface minus the WAN reference (same targets, no queue). Under load, interfaces with a higher weight should show a smaller queue delay. Red above %s ms.', IFLAT_HOT) +
			(secs.length > 1 || secs[0].gw !== null ? ' ' + t('Each gateway measures through its own queues and against its own reference.') : '') +
			(a.paused ? ' <b>' + t('Paused during the speed test.') + '</b>' : '') + '</p></div></div>';
		$('#scg_iflat').html(h);
	}

	/* Download/upload columns of one Autorate process; key = gateway ('' = single process) */
	var arHistBy = {};
	function arDirCols(a, key) {
		var hb = arHistBy[key] = arHistBy[key] || { down: [], up: [] }, h = '';
		['down', 'up'].forEach(function(d) {
			var x = a.dirs[d];
			if (!x) return;
			hb[d].push([x.shaper * 1000, x.achieved * 1000]);
			if (hb[d].length > 300) hb[d].shift();
			var hist = hb[d], mx = x.max * 1000;
			if (a.rhist && a.rhist[d] && a.rhist[d].length) {
				/* [t, limit kbit, achieved kbit] per second, gaps (service paused) stay as gaps in time */
				var rh = a.rhist[d], tEnd = rh[rh.length - 1][0];
				hist = [];
				var byT = {};
				rh.forEach(function(v) { byT[v[0]] = v; });
				for (var tt = tEnd - 299; tt <= tEnd; tt++) {
					if (byT[tt]) hist.push([byT[tt][1] * 1000, byT[tt][2] * 1000]);
					else if (hist.length) hist.push(hist[hist.length - 1]);
				}
			}
			h += '<div class="col-md-4"><b>' + (d == 'down' ? '&darr; Download' : '&uarr; Upload') + '</b> <small>' + esc(x.pipe) + '</small><br>' +
				'Limit <b>' + fmtRate(x.shaper * 1000) + '</b> &middot; ' + t('achieved') + ' ' + fmtRate(x.achieved * 1000) + '<br>' +
				'<small class="text-muted">' + fmtRate(x.min * 1000) + ' &hellip; ' + fmtRate(x.max * 1000) + ', ' +
				(x.learnbase ? '<span title="' + esc(t('Start value of the next transfer: the rate that last ran under load without congestion')) + '">' + t('learned base') + ' ' + fmtRate(x.learned * 1000) + '</span>' +
					(x.recovering ? ' <span title="' + esc(t('Line idle without congestion: the learned base returns slowly to the base')) + '">(' + t('recovering') + ')</span>' : '')
					: (x.idlemode === 'limiter' ? t('quiet line: limiter') + ' ' + fmtRate((x.target || x.max) * 1000) : t('Base') + ' ' + fmtRate(x.base * 1000))) + ' &middot; ' +
				esc(STATES[x.state] !== undefined ? STATES[x.state] : x.state) + '</small>' +
				'<svg class="scg-spark" viewBox="0 0 300 60" preserveAspectRatio="none">' +
				'<path class="ach" d="' + sparkPath(hist.map(function(v) { return v[1]; }), mx, 300, 60, true) + '"/>' +
				'<path class="lim" d="' + sparkPath(hist.map(function(v) { return v[0]; }), mx, 300, 60, false) + '"/></svg></div>';
		});
		return h;
	}
	var AR_LEGEND = '<div class="scg-legend"><span><i style="background:#d89b2b"></i>Limit</span><span><i style="background:#2f9e75"></i>' + t('achieved') + '</span></div>';

	function renderAutorate(data) {
		var a = data.autorate;
		if (a && a.multi && a.gws) { renderAutorateMulti(a); return; }
		if (!a || !a.control || !a.dirs || !Object.keys(a.dirs).length) { $('#scg_autorate').html(''); return; }
		var late = a.late ? a.late[0] + a.late[1] : 0;

		var fo = a.failover ? ' <span class="label label-warning">' + t('Failover: default route via %s', esc(a.failover.descr)) + '</span> <small>' +
			(a.failover.profile === 'backup' ? t('backup values active') : t('control paused')) + '</small>' : '';
		/* Queues per gateway: the active gateway is controlled, data cap = echo only, pings sleep while idle */
		if (a.gwactive) {
			fo += ' <span class="label label-primary" title="' + esc(t('Autorate controls the limiters of this gateway; the other pairs keep their configured bandwidth')) + '">' +
				t('Gateway %s', esc(a.gwactive)) + '</span>';
		}
		if (a.gwcap) fo += ' <span class="label label-warning" title="' + esc(t('Limited data volume: echo targets only, once per second, no reflectors and no latency probes')) + '">' + t('data cap') + '</span>';
		if (a.sleeping) fo += ' <span class="label label-default" title="' + esc(t('The line is idle; pings resume as soon as there is traffic')) + '">' + t('pings sleeping') + '</span>';
		var h = '<div class="panel panel-default" data-scg-sec="autorate"><div class="panel-heading"><h2 class="panel-title">Autorate' + fo + ' ' +
			' <small>' + (a.source ? t('measured at') + ' ' + esc(sourceText(a.source)) : '') +
			(a.resets ? ' &middot; ' + t('%s&times; reapplied after filter reload', a.resets) : '') +
			(a.discarded ? ' &middot; ' + t('%s samples discarded due to processing pause', a.discarded) : '') +
			(late ? ' &middot; ' + t('%s late replies (counted as lost)', late) : '') + '</small></h2></div><div class="panel-body"><div class="row">';
		h += arDirCols(a, '');
		if (a.discarded || a.resets || late) {
			h += '<div class="col-md-4"><small class="text-muted">' +
				(a.resets ? t('%s&times; reapplied after filter reload', a.resets) + '<br>' : '') +
				(a.discarded ? t('%s samples discarded due to processing pause', a.discarded) + '<br>' : '') +
				(late ? '<span title="' + esc(t('Replies that arrived after 2 s: Autorate pings %s, latency probes %s', a.late[0], a.late[1])) + '">' +
					t('%s late replies (counted as lost)', late) + '</span>' : '') + '</small></div>';
		}
		h += '</div>' + AR_LEGEND + '</div></div>';
		$('#scg_autorate').html(h);
	}

	/*
	 * Several gateways at once (Issue #22): one block per Autorate process with
	 * its state, limits, achieved rate, latency and the cuts of the last 5 minutes.
	 */
	function renderAutorateMulti(a) {
		var names = Object.keys(a.gws), nctl = 0, body = '';
		names.forEach(function(gw) {
			var g = a.gws[gw] || {}, st = g.gwstate || 'off';
			if (st === 'control') nctl++;
			var s = g.stats || {}, now = g.t || (Date.now() / 1000), cuts = 0, lastCut = null;
			(g.cuts || []).forEach(function(c) { if (c.t >= now - 300) { cuts++; lastCut = c; } });
			var late = g.late ? g.late[0] + g.late[1] : 0;
			var baseLat = g.hist && g.hist.length ? g.hist[g.hist.length - 1][6] : null;
			var hotLat = baseLat !== null && baseLat !== undefined && s.avg !== null && s.avg !== undefined && s.avg > baseLat + (g.threshold || 30);
			var lbl = gwStateLabel(st) +
				(gw === a.primary ? ' <span class="label label-primary" title="' + esc(t('Its interface carries the default route; latency per interface is measured here')) + '">' + t('default route') + '</span>' : '') +
				(g.gwcap ? ' <span class="label label-warning" title="' + esc(t('Limited data volume: echo targets only, once per second, no reflectors and no latency probes')) + '">' + t('data cap') + '</span>' : '') +
				(g.bloat ? ' <span class="label label-danger">' + t('Congestion detected') + '</span>' : '');
			var info = [];
			info.push(t('Latency') + ' <b' + (hotLat ? ' class="scg-hot"' : '') + '>' + (s.avg === null || s.avg === undefined ? '–' : s.avg + ' ms') + '</b>' +
				(s.loss ? ' <span class="' + (s.loss >= 5 ? 'scg-hot' : 'text-muted') + '">' + t('Loss') + ' ' + s.loss + ' %</span>' : ''));
			info.push('<span title="' + esc(lastCut ? t('Last cut: %s from %s to %s', lastCut.dir === 'down' ? 'Download' : 'Upload', fmtRate(lastCut.from * 1000), fmtRate(lastCut.to * 1000)) : '') + '">' +
				t('Cuts (5 min)') + ' <b>' + cuts + '</b></span>');
			if (g.source) info.push('<span class="text-muted">' + t('measured at') + ' ' + esc(sourceText(g.source)) + '</span>');
			if (late) info.push('<span class="text-muted">' + t('%s late replies (counted as lost)', late) + '</span>');
			var cols = g.dirs && Object.keys(g.dirs).length ? arDirCols(g, gw) : '<div class="col-md-8 text-muted"><small>' + t('No limits reported by this process.') + '</small></div>';
			body += '<div class="scg-argw" style="padding:6px 0;border-top:1px solid rgba(128,128,128,.25)">' +
				'<div style="margin-bottom:4px"><b>' + esc(gw) + '</b> ' + lbl + (g.gws && g.gws.length > 1 ? ' <small class="text-muted">' + esc(g.gws.join(', ')) + '</small>' : '') +
				' &nbsp; <small>' + info.join(' &middot; ') + '</small></div><div class="row">' + cols + '</div></div>';
		});
		if (!names.length) body = '<p class="text-muted" style="margin:0">' + t('No gateway is controlled by Autorate.') + '</p>';
		$('#scg_autorate').html('<div class="panel panel-default" data-scg-sec="autorate"><div class="panel-heading"><h2 class="panel-title">Autorate ' +
			'<small>' + t('Queues per gateway: %s of %s gateways controlled', nctl, names.length) + '</small></h2></div><div class="panel-body">' +
			body + AR_LEGEND + '</div></div>');
	}

	/*
	 * Interfaces in fixed groups: WAN, VPN, shaped, not shaped; sorted by
	 * name within each group so the list does not jump in live mode.
	 * VPN tunnels run encrypted over the WAN and are therefore not part of
	 * the WAN total.
	 */
	function renderIfaces(data) {
		if (!data.ifaces || !data.ifaces.length) { $('#scg_ifaces').html(''); return; }
		var head = '<div class="panel panel-default" data-scg-sec="ifaces"><div class="panel-heading"><h2 class="panel-title">Interfaces ' +
			'<small>' + t('Download / upload as seen from the internet') + '</small></h2></div>';
		var showIdle = $('#scg_idleifs').prop('checked'), showVpn = $('#scg_showvpn').prop('checked');
		var groups = { wan: [], vpn: [], shaped: [], unshaped: [] };
		var wanDown = 0, wanUp = 0, haveWan = false;
		data.ifaces.forEach(function(i) {
			if (i.kind === 'wan') { haveWan = true; wanDown += i.down || 0; wanUp += i.up || 0; groups.wan.push(i); }
			else if (i.kind === 'vpn') groups.vpn.push(i);
			else if (SHAPED[i.if]) groups.shaped.push(i);
			else groups.unshaped.push(i);
		});
		var labels = {
			wan: '<span class="label label-primary">WAN</span>',
			vpn: '<span class="label label-info">VPN</span>',
			shaped: null,
			unshaped: '<span class="label label-default">' + t('not shaped') + '</span>'
		};
		var titles = { wan: 'WAN', vpn: t('VPN tunnels (included in WAN)'), shaped: t('Shaped'), unshaped: t('Not shaped') };
		var rows = '';
		['wan', 'vpn', 'shaped', 'unshaped'].forEach(function(g) {
			var list = groups[g].slice().sort(function(a, b) { return a.descr.localeCompare(b.descr); });
			var body = '';
			list.forEach(function(i) {
				var idle = (i.down || 0) < IDLE_BPS && (i.up || 0) < IDLE_BPS;
				if (!showIdle && idle && g !== 'wan') return;
				if (g === 'vpn' && !showVpn) return;
				var typ = g === 'shaped' ? '<span class="label label-success">' + t('shaped') + ' (' + esc(SHAPED[i.if]) + ')</span>' : labels[g];
				if (MAYCHANGE && (g === 'shaped' || g === 'unshaped' || g === 'vpn')) {
					typ += ' <button type="button" class="btn btn-xs btn-default scg-resetif" data-if="' + esc(i.if) + '" data-descr="' + esc(i.descr) + '" data-vpn="' + (g === 'vpn' ? 1 : 0) + '" title="' +
						esc(g === 'vpn' ? t('End all connections through this tunnel (the tunnel itself stays up); they restart through the current queues and line')
							: t('End all connections of this interface; they restart through the current queues')) + '"><i class="fa-solid fa-rotate-left"></i> ' + t('Reset states') + '</button>';
				}
				IFNAME[i.real] = i.descr;
				var via = (g === 'vpn') ? carriesText(i.real) : (g === 'wan' ? '' : viaText(i.real));
				if (g === 'shaped') via += bypassText(i.real);
				body += '<tr class="' + (idle ? 'scg-idle' : '') + '"><td>' + esc(i.descr) + ' <small class="text-muted">' + esc(i.real) + '</small>' + via + '</td><td>' + typ + '</td>' +
					'<td class="scg-num">' + fmtRate(i.down) + '</td><td class="scg-num">' + fmtRate(i.up) + '</td></tr>';
			});
			if (body) rows += '<tr class="scg-group"><td colspan="4">' + titles[g] + '</td></tr>' + body;
		});
		/* WAN against the sum of the limiters */
		var limDown = 0, limUp = 0;
		data.pipes.forEach(function(p) {
			if (DOWNPIPES[p.name] && p.rate) limDown += p.rate;
			if (UPPIPES[p.name] && p.rate) limUp += p.rate;
		});
		/* Summenzeilen immer anzeigen; ohne Vorwert oder WAN als "–" */
		var summary = '';
		{
			var ok = haveWan && prev;
			if (!ok) { wanDown = wanUp = limDown = limUp = null; }
			var unDown = ok ? Math.max(0, wanDown - limDown) : null, unUp = ok ? Math.max(0, wanUp - limUp) : null;
			summary = '<tr class="scg-group"><td colspan="4">' + t('Total') + '</td></tr>' +
				'<tr><td colspan="2"><b>' + t('WAN total') + '</b></td><td class="scg-num"><b>' + fmtRate(wanDown) + '</b></td><td class="scg-num"><b>' + fmtRate(wanUp) + '</b></td></tr>' +
				'<tr><td colspan="2">' + t('of which via limiters') + '</td><td class="scg-num">' + fmtRate(limDown) + '</td><td class="scg-num">' + fmtRate(limUp) + '</td></tr>' +
				'<tr><td colspan="2">' + t('not shaped') + '</td>' +
				'<td class="scg-num' + (unDown > 0.1 * wanDown && unDown > 1e6 ? ' scg-hot' : '') + '">' + fmtRate(unDown) + '</td>' +
				'<td class="scg-num' + (unUp > 0.1 * wanUp && unUp > 1e6 ? ' scg-hot' : '') + '">' + fmtRate(unUp) + '</td></tr>';
		}
		summary += breakdownRows(ok);
		$('#scg_ifaces').html(head + '<div class="table-responsive panel-body">' +
			'<table class="table table-condensed" style="margin-bottom:0"><thead><tr><th>Interface</th><th>' + t('Type') + '</th>' +
			'<th class="scg-num">&darr; Download</th><th class="scg-num">&uarr; Upload</th></tr></thead><tbody>' + rows + summary +
			'</tbody></table></div></div>');
	}

	/*
	 * Issue #18: traffic of a shaped interface to the internet that did not go
	 * through its queues (measured from the pf states over the same window as
	 * the queue counters). Shown from 1 Mbit/s and 10 % of its internet traffic.
	 */
	function bypassMuch(v, tot) { return v >= 1e6 && v > 0.1 * tot; }
	function bypassText(real) {
		var b = BREAK && BREAK.bypass ? BREAK.bypass[real] : null;
		if (!b) return '';
		var dn = bypassMuch(b.down, b.inet[0]), up = bypassMuch(b.up, b.inet[1]);
		if (!dn && !up) return '';
		var old = (b.old[0] || 0) + (b.old[1] || 0);
		return '<br><small class="text-danger" title="' + esc(t('Connections of this interface to the internet that did not pass its queues in the last seconds (pf state counters minus queue counters). Usually connections started before the last Generate / Update: reset the states of this interface.')) + '">' +
			t('not through its queues:') + ' &darr; ' + fmtRate(b.down) + ' &uarr; ' + fmtRate(b.up) +
			(old > 0 ? ' &middot; ' + t('%s in connections older than the last Generate / Update', fmtRate(old)) : '') + '</small>';
	}
	function breakdownRows(ok) {
		var b = ok ? BREAK : null;
		var parts = [
			['queues', t('shaped interfaces, past their queues'), t('Connections of shaped interfaces that did not pass their queues, e.g. started before the last Generate / Update (see the interface rows; Reset states helps)')],
			['portfwd', t('port forwards not shaped'), t('Connections from the internet to port forwards that no limiter shapes (see the list of connections below)')],
			['vpnover', t('VPN tunnel overhead'), t('Traffic of pfSense\'s VPN client tunnels on the WAN minus the traffic inside the tunnels: encryption, headers, keepalives')],
			['self', t('pfSense itself'), t('Connections of pfSense itself without VPN tunnels: speed test, updates, DNS, packages')],
			['other', t('other'), t('Interfaces without limiter, connections to pfSense itself (e.g. VPN servers) and small timing differences between the counters')]
		];
		var h = '';
		parts.forEach(function(p) {
			var v = b ? b[p[0]] : null;
			h += '<tr class="text-muted"><td colspan="2" style="padding-left:24px" title="' + esc(p[2]) + '"><small>&#8627; ' + p[1] + '</small></td>' +
				'<td class="scg-num"><small>' + (v ? fmtRate(v[0]) : '–') + '</small></td><td class="scg-num"><small>' + (v ? fmtRate(v[1]) : '–') + '</small></td></tr>';
		});
		return h;
	}

	/* AJAX-POST mit CSRF-Token von pfSense */
	function postAct(params) {
		if (typeof csrfMagicToken !== 'undefined') params[typeof csrfMagicName !== 'undefined' ? csrfMagicName : '__csrf_magic'] = csrfMagicToken;
		return $.ajax({ url: 'status_limiters_live.php', type: 'POST', data: params, dataType: 'json' });
	}
	$(document).on('click', '.scg-resetif', function() {
		var b = $(this);
		var q = b.data('vpn') ? t('Reset all connections through the tunnel %s? Running downloads, calls and games through it are interrupted and reconnect through the current queues; the tunnel itself stays up.', b.data('descr'))
			: t('Reset all connections of %s? Running downloads, calls and games of this interface are interrupted and reconnect through the current queues.', b.data('descr'));
		if (!confirm(q)) return;
		b.prop('disabled', true);
		postAct({ act: 'resetif', 'if': b.data('if') }).done(function(r) {
			b.replaceWith('<small class="text-muted">' + (r.error ? esc(r.error) : t('%s connections ended', r.killed)) + '</small>');
		}).fail(function() { b.prop('disabled', false); alert(t('Query failed')); });
	});
	$(document).on('click', '.scg-killconn', function() {
		var b = $(this);
		b.prop('disabled', true);
		postAct({ act: 'killconn', ids: b.data('ids') }).done(function() {
			b.closest('tr').addClass('scg-idle').find('td:last').html('<small class="text-muted">' + t('ended') + '</small>');
		}).fail(function() { b.prop('disabled', false); alert(t('Query failed')); });
	});

	/* Verbindungen, die an den Limitern vorbei laufen koennen: alle 6 s, nur wenn das Panel offen ist */
	var CONN_GRP = {
		old: ['label-warning', t('older than last Generate / Update')],
		portfwd: ['label-danger', t('port forward, not shaped')],
		upnp: ['label-danger', t('UPnP/PCP mapping, not shaped')],
		self: ['label-default', t('pfSense itself')]
	};
	function fmtAge(s) {
		var h = Math.floor(s / 3600), m = Math.floor(s % 3600 / 60);
		return h ? h + ' h ' + m + ' min' : (m ? m + ' min' : s + ' s');
	}
	function renderConns(d) {
		var rows = '';
		(d.list || []).forEach(function(c) {
			var g = CONN_GRP[c.upnp ? 'upnp' : c.grp];
			rows += '<tr><td><span class="label ' + g[0] + '">' + g[1] + '</span></td><td>' + esc(c.ifdescr) + ' <small class="text-muted">' + esc(c.proto) + '</small></td>' +
				'<td>' + esc(c.client) + '</td><td>' + esc(c.remote) + (c.rule ? ' <small class="text-muted">' + esc(c.rule) + '</small>' : '') +
				(c.upnp ? ' <small class="text-danger">' + esc(t('port opened by a program through UPnP/PCP: filter rules are skipped')) +
					' (<a href="/status_upnp.php">' + esc(t('Status > UPnP IGD & PCP')) + '</a>)</small>' :
				(c.rdrpass ? ' <small class="text-danger">' + esc(t('NAT rule with "Pass": filter rules are skipped')) + '</small>' : '')) + '</td>' +
				'<td class="scg-num">' + fmtAge(c.age) + '</td><td class="scg-num">' + (c.rate === null ? '–' : fmtRate(c.rate)) + '</td>' +
				'<td>' + (MAYCHANGE ? '<button type="button" class="btn btn-xs btn-danger scg-killconn" data-ids="' + esc(c.ids) + '" title="' + esc(t('End this connection')) + '">' +
				'<i class="fa-solid fa-xmark"></i> Kill</button>' : '') + '</td></tr>';
		});
		var body = rows ? '<table class="table table-condensed" style="margin-bottom:0"><thead><tr><th>' + t('Why') + '</th><th>Interface</th><th>' + t('Client') + '</th>' +
			'<th>' + t('Remote') + '</th><th class="scg-num">' + t('Age') + '</th><th class="scg-num">' + t('Rate') + '</th><th></th></tr></thead><tbody>' + rows + '</tbody></table>'
			: '<p class="text-muted" style="margin:0">' + t('None found.') + '</p>';
		var p = $('#scg_conns .panel');
		var html = '<div class="panel panel-default" data-scg-sec="conns"><div class="panel-heading"><h2 class="panel-title">' + t('Connections that may bypass the limiters') +
			' <small>' + t('%s states', d.total) + (d.applied ? ' &middot; ' + t('last Generate / Update') + ' ' + new Date(d.applied * 1000).toLocaleString() : '') + '</small></h2></div>' +
			'<div class="table-responsive panel-body">' + body + '<p class="help-block" style="margin:6px 0 0">' +
			t('pf does not show which connection uses which queue, so this list shows candidates: connections of shaped interfaces that started before the last Generate / Update (they may have no queue or an outdated one; ending them makes the program reconnect through the current queues), port forwards that are not shaped (option for connections from the internet off, connection older than its rule, NAT rule with "Pass", or a port opened through UPnP/PCP), and connections of pfSense itself (e.g. VPN tunnels, not shaped by design). Rate = since the previous query.') +
			'</p></div></div>';
		$('#scg_conns').html(html);
		applyToggles();
	}
	var connTimer = null, ROUTES = {}, BREAK = null;
	function pollConns() {
		clearTimeout(connTimer);
		/* Auch fuer "ueber welches Gateway" im Panel Interfaces */
		var open = load(secKey('conns')) !== '0' || load(secKey('ifaces')) !== '0';
		if (paused || !open) {
			if (!$('#scg_conns .panel').length) renderConns({ list: [], total: '–' });
			connTimer = setTimeout(pollConns, 6000);
			return;
		}
		$.ajax({ url: 'status_limiters_live.php', data: { conns: 1 }, dataType: 'json', cache: false })
			.done(function(d) { ROUTES = d.routes || {}; BREAK = d.breakdown || null; renderConns(d); if (prev) { renderIfaces(prev); applyToggles(); } })
			.always(function() { connTimer = setTimeout(pollConns, 6000); });
	}
	/* "via PIAVPN_AMS 80 % · WAN 20 %" fuer ein Interface; nur wenn Policy-Routing im Spiel ist */
	function viaText(real) {
		var r = ROUTES[real];
		if (!r || !r.length) return '';
		var tot = 0;
		r.forEach(function(v) { tot += v[2]; });
		if (tot < 8000 || (r.length == 1 && r[0][0] === '')) return '';
		var parts = [];
		r.forEach(function(v) {
			var pc = Math.round(100 * v[2] / tot);
			if (pc >= 1) parts.push(esc(v[0] === '' ? t('default route') : v[1]) + ' ' + pc + ' %');
		});
		return parts.length ? '<br><small class="text-info" title="' + esc(t('Gateway of the current connections (policy routing), share of the traffic')) + '">' + t('via') + ' ' + parts.join(' &middot; ') + '</small>' : '';
	}
	/* Fuer VPN-Tunnel: von welchen Interfaces kommt der Verkehr? */
	function carriesText(real) {
		var parts = [], tot = 0, from = [];
		$.each(ROUTES, function(src, r) {
			r.forEach(function(v) { if (v[0] === real) { from.push([src, v[2]]); tot += v[2]; } });
		});
		if (tot < 8000) return '';
		from.sort(function(a, b) { return b[1] - a[1]; });
		from.forEach(function(f) {
			var pc = Math.round(100 * f[1] / tot);
			if (pc >= 1) parts.push(esc(IFNAME[f[0]] || f[0]) + ' ' + pc + ' %');
		});
		return parts.length ? '<br><small class="text-info">' + t('carries') + ' ' + parts.join(' &middot; ') + '</small>' : '';
	}
	var IFNAME = {};

	function renderAll(data) {
		renderCombined(data);
		renderLatency(data);
		renderIfLat(data);
		renderAutorate(data);
		renderIfaces(data);
		renderMatrix(data);
		renderPipes(data);
		applyToggles();
	}

	function poll() {
		if (paused) return;
		$.ajax({ url: 'status_limiters_live.php', data: { getstats: 1 }, dataType: 'json', cache: false })
			.done(function(data) {
				applyCfg(data.cfg);
				if (gwChosen() !== longGw) { longData = null; fetchLong(); }
				compute(data);
				renderAll(data);
				prev = data;
				$('#scg_status').text(t('As of') + ': ' + new Date().toLocaleTimeString());
			})
			.fail(function() { $('#scg_status').text(t('Query failed')); })
			.always(function() { schedule(); });
	}
	function schedule() {
		clearTimeout(timer);
		if (!paused) timer = setTimeout(poll, parseInt($('#scg_interval').val(), 10));
	}
	$('#scg_interval').on('change', schedule);
	$('#scg_hideidle, #scg_idlemode, #scg_unit, #scg_idleifs, #scg_showvpn').on('change', function() { if (prev) { renderIfaces(prev); renderMatrix(prev); renderPipes(prev); applyToggles(); } });
	$('#scg_pause').on('click', function() {
		paused = !paused;
		$(this).html(paused ? '<i class="fa-solid fa-play"></i> ' + t('Resume') : '<i class="fa-solid fa-pause"></i> ' + t('Pause'));
		if (!paused) { prev = null; poll(); }
	});
	poll();
	pollConns();
	/* Langzeitgraph: eigene Abfrage, neue Minutenwerte gibt es nur einmal pro Minute */
	fetchLong();
	setInterval(function() { if (!paused) fetchLong(); }, 60000);
});
//]]>
</script>

<?php include("foot.inc"); ?>
