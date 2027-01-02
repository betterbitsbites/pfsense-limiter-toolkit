<?php
/*
 * firewall_shaper_classgen.php
 *
 * Shaper Class Generator - GUI
 * Licensed under the Apache License, Version 2.0
 */

##|+PRIV
##|*IDENT=page-firewall-shaperclassgen
##|*NAME=Firewall: Traffic Shaper: Class Generator
##|*DESCR=Allow access to the 'Firewall: Traffic Shaper: Class Generator' page.
##|*MATCH=firewall_shaper_classgen.php*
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

$pgtitle = array(gettext("Firewall"), gettext("Traffic Shaper"), scg_t('Class Generator'));
$pglinks = array("", "firewall_shaper.php", "@self");
$shortcut_section = "trafficshaper-limiters";

function h($v) {
	return htmlspecialchars((string)$v, ENT_QUOTES, 'UTF-8');
}

$ifaces = scg_local_interfaces();
$pipes = scg_pipes();
$presets = scg_prio_presets();
$s = scg_load_settings();
$classes = scg_classes($s);
$gateways = scg_gateways();
$gwgroups = scg_gateway_groups();
$gwstatus = scg_gw_status();
$gwgroupifs = scg_gwgroup_ifaces();

/* Rows for all local interfaces */
$vrows = array();
foreach ($s['vlans'] as $v) {
	if (isset($v['if'])) {
		$vrows[$v['if']] = $v;
	}
}
$pipenames = array_keys($pipes);
foreach ($ifaces as $if => $descr) {
	if (!isset($vrows[$if])) {
		$vrows[$if] = array(
			'if' => $if, 'enable' => false,
			'tag' => scg_tag_suggest($descr),
			'prio' => 'mid', 'factor' => 0.5,
			'down' => $pipenames[0] ?? '', 'up' => $pipenames[1] ?? ($pipenames[0] ?? ''),
		);
	}
}

$input_errors = array();
$msgs = array();
$preview = null;

/* Vorlage(n) als JSON herunterladen (Issue #33) */
if (isset($_GET['tplexport'])) {
	$id = (string)$_GET['tplexport'];
	$t = scg_tpl_export($s, $id);
	if ($t !== null && preg_match('/^[a-z0-9_-]{1,32}$/', $id)) {
		header('Content-Type: application/json');
		header('Content-Disposition: attachment; filename="' . ($id === 'all' ? 'shaperclassgen-templates' : $id) . '.json"');
		echo json_encode($t, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE), "\n";
		exit;
	}
	$input_errors[] = scg_t('Template not found.');
}

if ($_POST && ($_POST['act'] ?? '') === 'resetstates') {
	/* Issue #54: nach neuen Queue-Nummern alle States zuruecksetzen */
	scg_reset_all_states();
	$msgs[] = scg_t('Firewall states reset. Connections are opened again and use the current queues.');
	$_POST = array();
}

if ($_POST && ($_POST['act'] ?? '') === 'orphans') {
	/* Verwaiste Objekte geloeschter Interfaces/Gateways entfernen (issue #35) */
	scg_remove_orphans($s, $input_errors, $msgs);
	$s = scg_load_settings();
	$pipes = scg_pipes();
	$vrows = array_intersect_key($vrows, $ifaces);
	$_POST = array();
}

if ($_POST && in_array($_POST['act'] ?? '', array('tplimport', 'tplremove'), true)) {
	/* Vorlagen importieren / entfernen: eigenes Formular, uebrige Einstellungen bleiben */
	if ($_POST['act'] === 'tplremove') {
		$id = (string)($_POST['tplid'] ?? '');
		if (isset($s['templates'][$id])) {
			$msgs[] = scg_t('Template "%s" removed.', $s['templates'][$id]['label']);
			$s = scg_tpl_remove($s, $id);
			scg_store_settings($s);
			write_config('ShaperClassGen: template removed');
		}
	} else {
		$list = array();
		$f = $_FILES['tplfiles'] ?? null;
		$n = is_array($f['name'] ?? null) ? count($f['name']) : 0;
		for ($i = 0; $i < $n; $i++) {
			if (($f['error'][$i] ?? UPLOAD_ERR_NO_FILE) === UPLOAD_ERR_NO_FILE) {
				continue;
			}
			$fname = basename((string)$f['name'][$i]);
			if ($f['error'][$i] !== UPLOAD_ERR_OK || !is_uploaded_file($f['tmp_name'][$i])) {
				$input_errors[] = scg_t('%s: upload failed', $fname);
				continue;
			}
			$list = array_merge($list, scg_tpl_parse((string)file_get_contents($f['tmp_name'][$i], false, null, 0, SCG_TPL_MAXSIZE + 1), $fname, $input_errors));
		}
		if (!$list && !$input_errors) {
			$input_errors[] = scg_t('No template file selected.');
		}
		if ($list) {
			$s = scg_tpl_import($s, $list, !empty($_POST['tplreplace']), $msgs, $input_errors);
			scg_store_settings($s);
			write_config('ShaperClassGen: templates imported');
			$msgs[] = scg_t('Click "Generate / Update" to apply.');
		}
	}
	$_POST = array();
}

if ($_POST) {
	$act = $_POST['act'] ?? 'save';

	if ($act == 'remove') {
		scg_remove_all($msgs);
		$pipes = scg_pipes();
	} else {
		/* Shaping-Modus: 'single' (ein Limiter-Paar je Interface) oder 'gateway' (Queues je Gateway) */
		$oldmode = (($s['mode'] ?? 'single') === 'gateway') ? 'gateway' : 'single';
		$newmode = in_array($_POST['mode'] ?? '', array('single', 'gateway'), true) ? $_POST['mode'] : $oldmode;
		$modeswitched = ($newmode !== $oldmode);
		$s['mode'] = $newmode;
		$vl = array();
		foreach ($ifaces as $if => $descr) {
			if (!isset($_POST['vl_tag'][$if])) {
				/* Zeile nicht angezeigt (Modus gateway: WAN-Mitglied einer Gateway-Gruppe): unveraendert, aber aus */
				$v = $vrows[$if];
				if ($newmode == 'gateway' && in_array($if, $gwgroupifs, true)) {
					$v['enable'] = false;
				}
				$vl[] = $v;
				continue;
			}
			$prio = $_POST['vl_prio'][$if] ?? 'mid';
			$factor = isset($presets[$prio]) ? $presets[$prio] : floatval(str_replace(',', '.', $_POST['vl_factor'][$if] ?? '0.5'));
			$vl[] = array(
				'if' => $if,
				'enable' => !empty($_POST['vl_enable'][$if]),
				'tag' => trim($_POST['vl_tag'][$if] ?? ''),
				'prio' => $prio,
				'factor' => $factor,
				'down' => $_POST['vl_down'][$if] ?? '',
				'up' => $_POST['vl_up'][$if] ?? '',
			);
			if ($newmode == 'gateway' && in_array($if, $gwgroupifs, true)) {
				$vl[count($vl) - 1]['enable'] = false;
			}
		}
		$s['vlans'] = $vl;
		if (isset($_POST['gw_present'])) {
			$s['gw'] = scg_gw_parse_post($s, $_POST);
		}
		/* Erster Wechsel auf "gateway": Limiter je Gateway vorbelegen (scg_gw_prefill, Part A) */
		if ($modeswitched && $newmode == 'gateway' && function_exists('scg_gw_prefill')) {
			$gwset = false;
			foreach ((array)$s['gw'] as $c) {
				if (is_array($c) && (($c['down'] ?? '') !== '' || ($c['up'] ?? '') !== '' || ($c['follow'] ?? '') !== '')) {
					$gwset = true;
				}
			}
			if (!$gwset) {
				$s['gw'] = scg_gw_prefill($s);
			}
		}
		foreach ($classes as $c => $d) {
			$s['classes'][$c] = array(
				'weight' => trim($_POST['cl_weight'][$c] ?? $d['weight']),
				'aqm' => $_POST['cl_aqm'][$c] ?? 'codel',
				'qlimit' => trim($_POST['cl_qlimit'][$c] ?? ''),
			);
		}
		$s['voip'] = array(
			'enable' => !empty($_POST['voip_enable']),
			'provider' => $_POST['voip_provider'] ?? 'Asterisk',
			'address' => trim($_POST['voip_address'] ?? ''),
		);
		$s['penalty'] = trim($_POST['penalty'] ?? '');
		$s['devudp'] = !empty($_POST['devudp']);
		$s['gamenets'] = array_values(array_intersect(array_keys(scg_gamenet_presets()), (array)($_POST['gamenets'] ?? array())));
		$s['gamenets_extra'] = trim($_POST['gamenets_extra'] ?? '');
		$s['gameservers'] = trim($_POST['gameservers'] ?? '');
		$s['asn_url'] = trim($_POST['asn_url'] ?? $s['asn_url']);
		$s['games'] = array_values(array_intersect(array_map('strval', array_keys(scg_games_all($s))), (array)($_POST['games'] ?? array())));
		$s['p2p'] = array_values(array_intersect(array_map('strval', array_keys(scg_p2p_all($s))), (array)($_POST['p2p'] ?? array())));
		foreach (scg_others_all($s) as $k => $d) {
			$val = $_POST['others'][$k] ?? '';
			$s['others'][$k] = ($val === '' || isset($classes[$val])) ? $val : '';
		}
		$s['srcports'] = !empty($_POST['srcports']);
		$s['ecn'] = !empty($_POST['ecn']);
		$s['latprobe'] = !empty($_POST['latprobe']);
		$s['inbound'] = !empty($_POST['inbound']);
		$s['latclass'] = isset($classes[$_POST['latclass'] ?? '']) ? $_POST['latclass'] : '';
		$s['aliasname'] = trim($_POST['aliasname'] ?? 'SCG_LOCALNETS');
		$s['localnets'] = trim($_POST['localnets'] ?? '');

		/* Schema gewechselt: Klassen umschluesseln, speichern und zur Kontrolle anzeigen */
		$newscheme = $_POST['scheme'] ?? scg_scheme($s);
		$switched = isset(scg_schemes()[$newscheme]) && $newscheme !== scg_scheme($s);
		if ($switched) {
			$s = scg_switch_scheme($s, $newscheme);
			$classes = scg_classes($s);
		}

		$active = scg_validate($s, $input_errors);
		$gwerrors = array();
		if ($newmode == 'gateway') {
			scg_validate_gw($s, $gwerrors);
		}
		/* Beim Moduswechsel wird trotzdem gespeichert, damit die Gateway-Tabelle erscheint */
		if (!$modeswitched || $act == 'preview') {
			$input_errors = array_merge($input_errors, $gwerrors);
			$gwerrors = array();
		}
		$input_errors = array_values(array_unique($input_errors));

		if (!$input_errors) {
			if (($switched || $modeswitched) && $act != 'preview') {
				scg_store_settings($s);
				if ($switched) {
					write_config("ShaperClassGen: class scheme changed to " . $newscheme);
					$msgs[] = scg_t('Class scheme changed. Classes and application assignments were converted automatically; check them below, then click "Generate / Update". Nothing has been generated yet.');
				}
				if ($modeswitched) {
					write_config("ShaperClassGen: shaping mode changed to " . $newmode);
					$msgs[] = scg_t('Shaping mode changed. Check the settings below, then click "Generate / Update" and reset the firewall states once (Diagnostics > States > Reset States). Nothing has been generated yet.');
					foreach (array_unique($gwerrors) as $e) {
						$msgs[] = $e;
					}
				}
			} elseif ($act == 'generate') {
				if ($active == 0) {
					$input_errors[] = scg_t('Enable at least one interface.');
				} else {
					scg_apply($s, $input_errors, $msgs);
					$pipes = scg_pipes();
				}
			} elseif ($act == 'preview') {
				$preview = scg_build_plan($s);
			} else {
				scg_store_settings($s);
				write_config("ShaperClassGen: settings saved");
				$msgs[] = scg_t('Settings saved (nothing generated yet).');
			}
		}
		foreach ($s['vlans'] as $v) {
			$vrows[$v['if']] = $v;
		}
	}
}

include("head.inc");

if ($input_errors) {
	print_input_errors($input_errors);
}
foreach ($msgs as $m) {
	print_info_box(h($m), 'info');
}
if (!empty($GLOBALS['scg_state_reset_hint'])):
?>
<div class="alert alert-warning">
	<form method="post" action="firewall_shaper_classgen.php" style="margin:0">
		<input type="hidden" name="act" value="resetstates">
		<?=h(scg_t('Reset all firewall states now? All connections break for a moment (including VPN tunnels) and are opened again through the current queues.'))?>
		<button type="submit" class="btn btn-sm btn-warning" onclick="return confirm(<?=h(json_encode(scg_t('Reset all firewall states?')))?>)"><i class="fa-solid fa-rotate"></i> <?=scg_t('Reset states')?></button>
	</form>
</div>
<?php
endif;
/* Issue #50: pf hat den letzten Regelsatz abgelehnt (nur, wenn nicht schon oben gemeldet) */
$ferr = scg_filter_load_error();
if ($ferr !== null && !array_filter((array)$input_errors, function ($e) use ($ferr) { return strpos($e, $ferr['text']) !== false; })) {
	print_info_box(h(scg_t('pfSense could not load the firewall rules (%s), so the firewall keeps running the previous rules and generated rules may not be active. Fix the cause, then click "Generate / Update". pfSense reports: %s', date('Y-m-d H:i:s', $ferr['t']), $ferr['text'])), 'danger');
}

scg_tabs('classgen');
$simple = (scg_scheme($s) == 'simple');
$gwmode = (($s['mode'] ?? 'single') === 'gateway');
/* Im Modus "gateway" keine WAN-Mitglieder von Gateway-Gruppen als Interface anbieten */
$ifshown = $gwmode ? array_diff_key($ifaces, array_flip($gwgroupifs)) : $ifaces;

if (empty($pipes)) {
	print_info_box(scg_t('No limiters exist yet. First create one download and one upload limiter under Firewall &gt; Traffic Shaper &gt; Limiters (scheduler WF2Q+).'), 'warning', false);
}

function pipe_select($name, $sel, $pipes) {
	$o = '<select class="form-control" name="' . h($name) . '">';
	$o .= '<option value="">-</option>';
	foreach ($pipes as $pn => $pd) {
		$o .= '<option value="' . h($pn) . '"' . ($pn === $sel ? ' selected' : '') . '>' . h($pn) . ($pd['bw'] ? ' (' . h($pd['bw']) . ')' : '') . '</option>';
	}
	return $o . '</select>';
}

/* Limiter-Auswahl je Gateway; $follow = Gruppe => Text "now: down / up" (nur VPN, im Download-Feld) */
function gw_pipe_select($name, $sel, $pipes, $follow = array(), $selfollow = '') {
	$o = '<select class="form-control scg-gwsel" name="' . h($name) . '">';
	$o .= '<option value="">' . h(scg_t('– not shaped –')) . '</option>';
	foreach ($pipes as $pn => $pd) {
		$o .= '<option value="' . h($pn) . '"' . ($selfollow === '' && $pn === $sel ? ' selected' : '') . '>' . h($pn) . ($pd['bw'] ? ' (' . h($pd['bw']) . ')' : '') . '</option>';
	}
	if ($follow) {
		$o .= '<optgroup label="' . h(scg_t('Follow the WAN of the tunnel')) . '">';
		foreach ($follow as $grp => $now) {
			if ($grp === SCG_GW_DEFAULT) {
				$dg = (string)scg_cfg_get('gateways/defaultgw4', '');
				$lbl = scg_t('follows the default gateway of pfSense (%s)', $dg !== '' ? $dg : scg_t('automatic'));
			} else {
				$lbl = scg_t('follows the WAN of the tunnel (%s)', $grp);
			}
			$o .= '<option value="' . h('follow:' . $grp) . '" data-now="' . h($now) . '"' . ($selfollow === $grp ? ' selected' : '') . '>' . h($lbl) . '</option>';
		}
		$o .= '</optgroup>';
	}
	return $o . '</select>';
}

/* Hinweis unter einem VPN-Gateway: erkannter Transport und empfohlene Einstellung (issue #29) */
function gw_vpn_hint($gname, $c, $s, $gws) {
	$t = scg_gw_vpn_transport($gws[$gname] ?? array(), $gws);
	if ($t['server']) {
		/* OpenVPN-Server: nur Information, keine Warnung (issue #30) */
		$txt = $t['gw'] !== ''
			? scg_t('OpenVPN server, bound to %s. To shape its tunnel, use the limiters of %s.', $gws[$t['gw']]['descr'] ?? $t['gw'], $t['gw'])
			: scg_t('OpenVPN server. To shape its tunnel, use the limiters of the WAN it runs over.');
		return '<div class="help-block" style="margin:4px 0 0;max-width:420px"><small>' . h($txt) . '</small></div>';
	}
	if ($t['type'] === 'wireguard') {
		$txt = scg_t('WireGuard: its packets take the default route. Recommended: follow the default gateway of pfSense.');
	} elseif ($t['type'] === 'openvpn' && $t['gw'] !== '') {
		$txt = scg_t('OpenVPN, bound to %s. Recommended: the limiters of %s.', $gws[$t['gw']]['descr'] ?? $t['gw'], $t['gw']);
	} elseif ($t['type'] === 'openvpn' && $t['follow'] !== SCG_GW_DEFAULT) {
		$txt = scg_t('OpenVPN over the gateway group %s. Recommended: follow %s.', $t['follow'], $t['follow']);
	} elseif ($t['type'] === 'openvpn' && $t['bind'] === 'any') {
		$txt = scg_t('OpenVPN on interface "any": its packets take the default route. Recommended: follow the default gateway of pfSense. Better: set the client\'s interface to the gateway group (VPN > OpenVPN > Clients); pfSense then restarts it right after a failover, on "any" the tunnel only reconnects after its keepalive timeout.');
	} else {
		$txt = scg_t('Recommended: follow the default gateway of pfSense, if the tunnel\'s packets take the default route; otherwise follow the gateway group or use the limiters of the WAN it runs over.');
	}
	if (($c['follow'] ?? '') === '' && ($c['down'] ?? '') === '' && ($c['up'] ?? '') === '') {
		/* bewusst ungeshapt: Empfehlung nur als Information (issue #34) */
		$ok = true;
	} elseif ($t['gw'] !== '') {
		$w = $s['gw'][$t['gw']] ?? array();
		$ok = ($c['follow'] ?? '') === '' && ($c['down'] ?? '') === ($w['down'] ?? '') && ($c['up'] ?? '') === ($w['up'] ?? '') && ($c['down'] ?? '') !== '';
	} else {
		$ok = ($c['follow'] ?? '') === $t['follow'];
	}
	return '<div class="help-block' . ($ok ? '' : ' text-warning') . '" style="margin:4px 0 0;max-width:420px"><small>' . h($txt)
		. ($ok ? '' : ' <b>' . h(scg_t('The current setting differs.')) . '</b>') . '</small></div>';
}

/* Kennzeichnung importierter Vorlagen in den Listen */
function tpl_mark($d) {
	return empty($d['tpl']) ? '' : ' <small class="text-info">(' . h(scg_t('imported')) . ')</small>';
}

function class_select($name, $sel, $classes, $allowEmpty = true) {
	$o = '<select class="form-control input-sm" name="' . h($name) . '">';
	if ($allowEmpty) {
		$o .= '<option value="">- (qDefault)</option>';
	}
	foreach ($classes as $c => $d) {
		if ($c == 'qDefault') {
			continue;
		}
		$o .= '<option value="' . h($c) . '"' . ($c === $sel ? ' selected' : '') . '>' . h($c) . '</option>';
	}
	return $o . '</select>';
}
?>

<?php $orph = scg_orphans($s); if ($orph['rules'] + $orph['queues'] > 0):
	$what = array();
	foreach ($orph['ifs'] as $oif => $otag) {
		$what[] = scg_t('interface %s', $otag !== '' ? $otag : $oif);
	}
	foreach ($orph['gws'] as $ogw) {
		$what[] = scg_t('gateway %s', $ogw);
	}
?>
<div class="panel panel-warning">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Orphaned objects')?></h2></div>
	<div class="panel-body">
		<p><?=h(scg_t('%d generated rules and %d queues belong to interfaces or gateways that no longer exist in pfSense:', $orph['rules'], $orph['queues']))?>
		<b><?=h(implode(', ', $what))?></b>.</p>
		<p class="help-block"><?=scg_t('Removing them drops these entries from the settings and updates the generated objects with the saved settings. Queue numbers and the tracker IDs of unchanged rules stay.')?></p>
		<form method="post" action="firewall_shaper_classgen.php">
			<input type="hidden" name="act" value="orphans">
			<button type="submit" class="btn btn-sm btn-warning" onclick="return confirm(<?=h(json_encode(scg_t('Remove the orphaned rules and queues?')))?>)"><i class="fa-solid fa-broom"></i> <?=scg_t('Remove orphaned objects')?></button>
		</form>
	</div>
</div>
<?php endif; ?>

<?php if ($preview !== null): ?>
<div class="panel panel-info">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Preview (not applied yet)')?></h2></div>
	<div class="panel-body">
		<p><?=scg_t('%d queues, %d floating match rules.', count($preview['queues']), count($preview['rules']))?>
		<?=scg_t('Rules per interface:')?>
		<?php foreach ($preview['perif'] as $if => $n): ?>
			<b><?=h($ifaces[$if] ?? $if)?></b>: <?=$n?> &nbsp;
		<?php endforeach; ?>
		<?php if ($preview['probes']): ?>
			<?=scg_t('Latency probes:')?> <?=count($preview['probes'])?>
		<?php endif; ?></p>
		<?php foreach ($preview['notes'] as $n): ?>
			<p class="text-warning"><?=h($n)?></p>
		<?php endforeach; ?>
		<table class="table table-condensed table-striped">
			<thead><tr><th>Limiter</th><th>Queue</th><th><?=scg_t('Weight')?></th><th>AQM</th><th><?=scg_t('Description')?></th></tr></thead>
			<tbody>
			<?php foreach ($preview['queues'] as $q): ?>
				<tr><td><?=h($q['pipe'])?></td><td><?=h($q['name'])?></td><td><?=h($q['weight'])?></td><td><?=h($q['aqm'])?></td><td><?=h($q['description'])?></td></tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<details><summary><?=scg_t('Show rules')?></summary>
		<table class="table table-condensed">
			<thead><tr><th>Interface</th><th>Proto</th><th><?=scg_t('Source')?></th><th><?=scg_t('Destination')?></th><th>In (Upload)</th><th>Out (Download)</th><th><?=scg_t('Description')?></th></tr></thead>
			<tbody>
			<?php $allifs = get_configured_interface_with_descr(); foreach ($preview['rules'] as $r):
				$src = isset($r['source']['any']) ? 'any' : ($r['source']['address'] ?? ($r['source']['network'] ?? ''));
				if (isset($r['source']['port'])) { $src .= ':' . $r['source']['port']; }
				if (isset($r['destination']['any'])) {
					$dst = 'any';
				} else {
					$dst = (isset($r['destination']['not']) ? '!' : '') . $r['destination']['address'] . (isset($r['destination']['port']) ? ':' . $r['destination']['port'] : '');
				}
				$rif = implode(', ', array_map(function ($x) use ($allifs) { return $allifs[$x] ?? $x; }, explode(',', $r['interface'])));
				$proto = ($r['protocol'] ?? 'any') . ' ' . $r['ipprotocol'] . (($r['direction'] ?? 'in') == 'out' ? ' out' : '') . (!empty($r['dscp']) ? ' tos ' . $r['dscp'] : '') . (!empty($r['tagged']) ? ' tagged ' . $r['tagged'] : '') . (!empty($r['tag']) ? ' tag ' . $r['tag'] : '');
			?>
				<tr><td><?=h($rif)?></td><td><?=h($proto)?></td><td><?=h($src)?></td><td><?=h($dst)?></td><td><?=h($r['dnpipe'])?></td><td><?=h($r['pdnpipe'])?></td><td><?=h($r['descr'])?></td></tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		</details>
	</div>
</div>
<?php endif; ?>

<form method="post" action="firewall_shaper_classgen.php">

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Shaping mode')?></h2></div>
	<div class="panel-body">
		<div class="radio" style="margin-top:0"><label><input type="radio" name="mode" value="single" class="scg-mode" <?=!$gwmode ? 'checked' : ''?>> <?=scg_t('One limiter pair for all interfaces (as before)')?></label></div>
		<div class="radio"><label><input type="radio" name="mode" value="gateway" class="scg-mode" <?=$gwmode ? 'checked' : ''?>> <?=scg_t('Queues per gateway')?></label></div>
		<span class="help-block"><?=scg_t('With queues per gateway, the interface rules only mark the traffic with interface and class. Each gateway interface puts marked traffic into the queues of the limiters assigned below, so the queue follows the line a connection actually leaves through (failover, load balancing, VPN). Switching the mode needs one state reset after "Generate / Update".')?></span>
	</div>
</div>

<?php if ($gwmode):
	/* Text "now: <down> / <up>" je Gateway-Gruppe fuer VPN-Gateways, die der Gruppe folgen */
	$grpnow = array();
	/* zuerst: Standard-Gateway der pfSense (Gruppe oder einzelnes Gateway) */
	$fn = scg_gw_follow_now($s, SCG_GW_DEFAULT, $gwstatus);
	$grpnow[SCG_GW_DEFAULT] = scg_t('now: %s', $fn ? $fn[0] . ' / ' . $fn[1] : scg_t('not shaped'));
	foreach ($gwgroups as $grp => $members) {
		$fn = scg_gw_follow_now($s, $grp, $gwstatus);
		$grpnow[$grp] = scg_t('now: %s', $fn ? $fn[0] . ' / ' . $fn[1] : scg_t('not shaped'));
	}
?>
<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Limiters per gateway')?></h2></div>
	<div class="panel-body">
		<input type="hidden" name="gw_present" value="1">
		<?php if (!$gateways): ?>
			<p class="text-warning"><?=scg_t('No gateways found (System > Routing > Gateways).')?></p>
		<?php else: ?>
		<table class="table table-condensed table-striped">
			<thead><tr><th>Gateway</th><th>Interface</th><th><?=scg_t('Type')?></th><th><?=scg_t('Download limiter')?></th><th><?=scg_t('Upload limiter')?></th><th><?=scg_t('Limited data volume')?></th><th>Status</th></tr></thead>
			<tbody>
			<?php foreach ($gateways as $gname => $g):
				$isvpn = ($g['kind'] == 'vpn');
				if (!is_array($s['gw'][$gname] ?? null)) {
					/* neues Gateway: ungeshapt, die Empfehlung steht im Hinweis (issue #34) */
					$s['gw'][$gname] = array('down' => '', 'up' => '', 'cap' => false, 'follow' => '');
				}
				$c = is_array($s['gw'][$gname] ?? null) ? $s['gw'][$gname] : array();
				$vpnhint = $isvpn ? gw_vpn_hint($gname, $c, $s, $gateways) : '';
				$fol = $isvpn ? (string)($c['follow'] ?? '') : '';
				$st = $gwstatus[$gname] ?? 'unknown';
				$stl = array();
				$stl[] = $st == 'online' ? '<span class="text-success">' . h(scg_t('online')) . '</span>'
					: ($st == 'down' ? '<span class="scg-hot">' . h(scg_t('down')) . '</span>' : '<span class="text-muted">' . h(scg_t('unknown')) . '</span>');
				foreach ($gwgroups as $grp => $members) {
					if (isset($members[$gname])) {
						$stl[] = scg_gw_group_active($grp, $gwstatus) === $gname ? h(scg_t('active in %s', $grp)) : h(scg_t('standby in %s (tier %s)', $grp, $members[$gname]));
					}
				}
			?>
				<tr>
					<td><b><?=h($gname)?></b><?=!empty($g['default']) ? ' <small class="text-muted">(' . h(scg_t('default')) . ')</small>' : ''?></td>
					<td><?=h($g['descr'])?> <small class="text-muted">(<?=h($g['real'])?>)</small></td>
					<td><?=$isvpn ? 'VPN' : 'WAN'?></td>
					<td><?=gw_pipe_select("gw_down[{$gname}]", $c['down'] ?? '', $pipes, $isvpn ? $grpnow : array(), $fol)?><?=$vpnhint?></td>
					<td><span class="scg-gwup"<?=$fol !== '' ? ' style="display:none"' : ''?>><?=gw_pipe_select("gw_up[{$gname}]", $c['up'] ?? '', $pipes)?></span>
						<span class="scg-gwnow text-muted"<?=$fol === '' ? ' style="display:none"' : ''?>><?=$fol !== '' ? h($grpnow[$fol] ?? '') : ''?></span></td>
					<td><?php if (!$isvpn): ?><input type="checkbox" name="gw_cap[<?=h($gname)?>]" value="1" <?=!empty($c['cap']) ? 'checked' : ''?>><?php else: ?>&ndash;<?php endif; ?></td>
					<td><?=implode('<br>', $stl)?></td>
				</tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<?php endif; ?>
		<p><b><?=scg_t('Gateway groups')?></b><br>
		<?php if (!$gwgroups): ?>
			<span class="text-muted"><?=scg_t('none')?></span>
		<?php endif; ?>
		<?php foreach ($gwgroups as $grp => $members): $ga = scg_gw_group_active($grp, $gwstatus); ?>
			<?=h($grp)?>: <?=implode(' &middot; ', array_map(function ($m, $t) { return h(scg_t('%s (tier %s)', $m, $t)); }, array_keys($members), $members))?>
			&ndash; <?=h(scg_t('active: %s', $ga ?? scg_t('none')))?><br>
		<?php endforeach; ?></p>
		<span class="help-block"><?=scg_t('Gateways with the same two limiters share them (e.g. a VPN tunnel that runs over the same line as the WAN). A VPN gateway can instead follow a gateway group: its traffic then uses the limiters of the group member that is currently active, and the rules are updated automatically when the group switches. Or it follows the default gateway of pfSense (System > Routing): useful for tunnels that are not bound to a gateway group, e.g. WireGuard, whose packets take the default route. Gateways without limiters are not shaped.')?>
		<?=scg_t('Limited data volume (e.g. LTE/5G with a data plan): Autorate pings such a line only with the echo targets, once per second and not at all while the line is idle; no reflectors, no latency probes and no scheduled speed test.')?></span>
	</div>
</div>
<?php endif; ?>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('1. Framework: interfaces and limiters')?></h2></div>
	<div class="panel-body">
		<?php if ($gwmode): ?>
		<p class="help-block"><?=scg_t('For every enabled interface, %d child queues are created under the limiters of every gateway (see "Limiters per gateway"). Queue weight = class weight &times; priority factor (1&ndash;100). The limiters must use the <b>WF2Q+</b> scheduler. Interfaces of gateway group members are not offered.', count($classes))?></p>
		<?php else: ?>
		<p class="help-block"><?=scg_t('For every enabled interface, %d child queues are created under the selected download and upload limiter. Queue weight = class weight &times; priority factor (1&ndash;100). The limiter must use the <b>WF2Q+</b> scheduler. If only one interface is active, it still gets the full bandwidth.', count($classes))?></p>
		<?php endif; ?>
		<?=scg_limiter_hint_html()?>
		<table class="table table-condensed table-striped">
			<thead><tr><th><?=scg_t('Active')?></th><th>Interface</th><th><?=scg_t('Tag')?></th><th><?=scg_t('Priority')?></th><th><?=scg_t('Factor (for "Custom")')?></th><?php if ($gwmode): ?><th><?=scg_t('Limiters')?></th><?php else: ?><th><?=scg_t('Download limiter')?></th><th><?=scg_t('Upload limiter')?></th><?php endif; ?></tr></thead>
			<tbody>
			<?php foreach ($ifshown as $if => $descr): $v = $vrows[$if];
				$vtag = (string)($v['tag'] ?? '');
				if ($gwmode && $vtag === '') {
					$vtag = scg_tag_suggest($descr);
				}
			?>
				<tr>
					<td><input type="checkbox" name="vl_enable[<?=h($if)?>]" value="1" <?=!empty($v['enable']) ? 'checked' : ''?>></td>
					<td><?=h($descr)?> <small class="text-muted">(<?=h($if)?>)</small></td>
					<td><input class="form-control" type="text" maxlength="10" name="vl_tag[<?=h($if)?>]" placeholder="<?=h(scg_tag_suggest($descr))?>" value="<?=h($vtag)?>"></td>
					<td><select class="form-control" name="vl_prio[<?=h($if)?>]">
						<?php foreach (array('high' => scg_t('High (1.0)'), 'mid' => scg_t('Medium (0.5)'), 'low' => scg_t('Low (0.2)'), 'custom' => scg_t('Custom')) as $pk => $pl): ?>
							<option value="<?=$pk?>" <?=($v['prio'] ?? 'mid') == $pk ? 'selected' : ''?>><?=$pl?></option>
						<?php endforeach; ?>
					</select></td>
					<td><input class="form-control" type="text" name="vl_factor[<?=h($if)?>]" value="<?=h($v['factor'])?>"></td>
					<?php if ($gwmode): ?>
					<td class="text-muted"><?=scg_t('by gateway')?>
						<input type="hidden" name="vl_down[<?=h($if)?>]" value="<?=h($v['down'] ?? '')?>">
						<input type="hidden" name="vl_up[<?=h($if)?>]" value="<?=h($v['up'] ?? '')?>"></td>
					<?php else: ?>
					<td><?=pipe_select("vl_down[{$if}]", $v['down'] ?? '', $pipes)?></td>
					<td><?=pipe_select("vl_up[{$if}]", $v['up'] ?? '', $pipes)?></td>
					<?php endif; ?>
				</tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<?php if ($pipes):
			$usedp = array();
			foreach ($gwmode ? (array)$s['gw'] : array() as $gc) {
				if (is_array($gc)) {
					$usedp[$gc['down'] ?? ''] = true;
					$usedp[$gc['up'] ?? ''] = true;
				}
			}
			foreach ($gwmode ? array() : $vrows as $vr) {
				if (!empty($vr['enable'])) {
					$usedp[$vr['down'] ?? ''] = true;
					$usedp[$vr['up'] ?? ''] = true;
				}
			}
		?>
		<p class="help-block"><?=scg_t('Existing limiters:')?>
		<?php foreach ($pipes as $pn => $pd): ?>
			<b><?=h($pn)?></b> <?=h($pd['bw'])?>, Scheduler <?=h($pd['sched'] ?: '?')?>, <?=h($pd['nq'])?> Queues<?php
			if (isset($usedp[$pn]) && $pd['sched'] !== '' && stripos($pd['sched'], 'wf2q') === false && stripos($pd['sched'], 'qfq') === false) {
				echo ' <span class="scg-hot">(' . scg_t('not WF2Q+!') . ')</span>';
			} ?>; &nbsp;
		<?php endforeach; ?></p>
		<?php endif; ?>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('2. Classes')?></h2></div>
	<div class="panel-body">
		<div class="row" style="margin-bottom:8px">
			<div class="col-sm-3"><label for="scg_scheme"><?=scg_t('Class scheme')?></label></div>
			<div class="col-sm-9">
				<select class="form-control" name="scheme" id="scg_scheme">
					<?php foreach (scg_schemes() as $sk => $sl): ?>
						<option value="<?=h($sk)?>" <?=scg_scheme($s) == $sk ? 'selected' : ''?>><?=h(scg_t($sl))?></option>
					<?php endforeach; ?>
				</select>
				<span class="help-block"><?=scg_t('<b>Four classes</b> sort traffic by behaviour and are easier to tune: real-time (telephony, games, DNS &ndash; small flows that must never wait), interactive (remote sessions), default and bulk (downloads, backups, P2P, which may take all free bandwidth but always yield). <b>Seven classes</b> follow the pfSense wizard. When you switch, classes and application assignments are converted automatically and shown for review; existing rules and queues are only replaced with "Generate / Update". Afterwards reset the firewall states once.')?></span>
			</div>
		</div>
		<table class="table table-condensed table-striped">
			<thead><tr><th><?=scg_t('Class')?></th><th><?=scg_t('Base weight (1&ndash;100)')?></th><th>AQM</th><th><?=scg_t('Queue length')?></th><th><?=scg_t('Contents')?></th></tr></thead>
			<tbody>
			<?php foreach ($classes as $c => $d): $cs = $s['classes'][$c]; ?>
				<tr>
					<td><b><?=h($c)?></b></td>
					<td><input class="form-control" type="number" min="1" max="100" name="cl_weight[<?=h($c)?>]" value="<?=h($cs['weight'])?>"></td>
					<td><select class="form-control" name="cl_aqm[<?=h($c)?>]">
						<option value="codel" <?=$cs['aqm'] == 'codel' ? 'selected' : ''?>>CoDel</option>
						<option value="droptail" <?=$cs['aqm'] == 'droptail' ? 'selected' : ''?>>Tail Drop</option>
					</select></td>
					<td><input class="form-control" type="text" placeholder="<?=h($cs['aqm'] == 'codel' ? (string)SCG_QLIMIT_CODEL : scg_t('pfSense default (50)'))?>" name="cl_qlimit[<?=h($c)?>]" value="<?=h($cs['qlimit'])?>"></td>
					<td><small><?=h(scg_t($d['hint']))?></small></td>
				</tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<span class="help-block" style="margin-top:-12px"><?=scg_t('Queue length in packets. Empty: %s for CoDel classes, pfSense default (50) for Tail Drop. With only 50 packets the weights hardly work at high bandwidth (the queues overflow before the scheduler can share), CoDel still keeps the delay short with a long queue. With Tail Drop a long queue means high latency.', (string)SCG_QLIMIT_CODEL)?></span>
		<label><input type="checkbox" name="ecn" value="1" <?=!empty($s['ecn']) ? 'checked' : ''?>> <?=scg_t('Enable ECN on the queues')?></label>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t($simple ? '3. Matching: devices and VoIP' : '3. Matching: VoIP and penalty box')?></h2></div>
	<div class="panel-body">
		<div class="row">
			<div class="col-sm-3"><label><input type="checkbox" name="voip_enable" value="1" <?=!empty($s['voip']['enable']) ? 'checked' : ''?>> <?=scg_t('Prioritize VoIP')?></label></div>
			<div class="col-sm-4"><select class="form-control" name="voip_provider">
				<?php foreach (scg_voip_list() as $k => $d): ?>
					<option value="<?=h($k)?>" <?=$s['voip']['provider'] == $k ? 'selected' : ''?>><?=h(scg_t($d['label']))?></option>
				<?php endforeach; ?>
			</select></div>
			<?php if (!$simple): ?>
			<div class="col-sm-5"><input class="form-control" type="text" name="voip_address" placeholder="<?=h(scg_t('Optional: IP/alias of the VoIP device (replaces the port list)'))?>" value="<?=h($s['voip']['address'])?>"></div>
			<?php endif; ?>
		</div>
		<?php if ($simple): ?>
		<br>
		<div class="row">
			<div class="col-sm-3"><b><?=scg_t('Real-time devices')?></b> &rarr; qRealtime</div>
			<div class="col-sm-9"><input class="form-control" type="text" name="voip_address" placeholder="<?=h(scg_t('Optional: IP/alias of VoIP phones, game consoles, gaming PCs'))?>" value="<?=h($s['voip']['address'])?>"></div>
		</div>
		<?php endif; ?>
		<div class="row">
			<div class="col-sm-9 col-sm-offset-3">
				<label style="font-weight:normal"><input type="checkbox" name="devudp" value="1" <?=!empty($s['devudp']) ? 'checked' : ''?>> <?=scg_t('Only UDP traffic of these devices (recommended)')?></label>
				<span class="help-block"><?=scg_t('Game and voice traffic is almost always UDP, while game downloads, updates and stores use TCP or QUIC (UDP 443). With this option a 60 GB console update stays in qDefault instead of running at real-time weight. Without it, the entire traffic of the device is prioritized.')?></span>
			</div>
		</div>
		<br>
		<div class="row">
			<div class="col-sm-3"><b><?=scg_t($simple ? 'Bulk devices / penalty box' : 'Penalty box')?></b> &rarr; <?=h(scg_role_class($s, 'low'))?></div>
			<div class="col-sm-9"><input class="form-control" type="text" name="penalty" placeholder="<?=h(scg_t($simple ? 'Optional: IP/alias whose entire traffic goes to qBulk (backup server, download box, penalty box)' : 'Optional: IP/alias whose entire traffic goes to qOthersLow'))?>" value="<?=h($s['penalty'])?>"></div>
		</div>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('4. Matching: games')?> &rarr; <?=h(scg_role_class($s, 'games'))?>
		<label class="pull-right" style="font-weight:normal;margin:0"><input type="checkbox" class="scg-all" data-target="games[]"> <?=scg_t('All')?></label></h2></div>
	<div class="panel-body">
		<p class="help-block"><?=scg_t('Current platforms with the ports documented by the vendors (game traffic only, no download ports). Many modern games use changing UDP ports on cloud servers; for those, use the game networks below or the real-time devices.')?></p>
		<div class="row">
		<?php foreach (scg_games_all($s) as $k => $d): if (empty($d['m'])) continue; ?>
			<div class="col-sm-4"><label><input type="checkbox" name="games[]" value="<?=h($k)?>" <?=in_array((string)$k, (array)$s['games'], true) ? 'checked' : ''?>> <?=h(empty($d['tpl']) ? scg_t($d['label']) : $d['label'])?><?=tpl_mark($d)?></label></div>
		<?php endforeach; ?>
		</div>
		<?php $legacy_on = count(array_filter((array)$s['games'], function($k) { $l = scg_games_list(); return isset($l[$k]) && empty($l[$k]['m']); })); ?>
		<details <?=$legacy_on ? 'open' : ''?> style="margin-top:8px"><summary><?=scg_t('Legacy list of the pfSense wizard (games from 2004&ndash;2010)')?><?=$legacy_on ? ' (' . $legacy_on . ')' : ''?></summary>
		<div class="row" style="margin-top:6px">
		<?php foreach (scg_games_list() as $k => $d): if (!empty($d['m'])) continue; ?>
			<div class="col-sm-3"><label><input type="checkbox" name="games[]" value="<?=h($k)?>" <?=in_array($k, (array)$s['games']) ? 'checked' : ''?>> <?=h(scg_label($d))?></label></div>
		<?php endforeach; ?>
		</div>
		</details>
		<div class="row" style="margin-top:10px">
			<div class="col-sm-3"><label><?=scg_t('Game servers')?></label></div>
			<div class="col-sm-9"><input class="form-control" type="text" name="gameservers" placeholder="<?=h(scg_t('e.g. mc.example.net 203.0.113.10 or an alias'))?>" value="<?=h($s['gameservers'])?>">
			<span class="help-block"><?=scg_t('The servers you play on (IP, network, host name or one existing alias, separated by spaces). All traffic to them, TCP and UDP, goes to the class above &ndash; for games that use TCP or changing ports, e.g. Minecraft Java. Host names are resolved by pfSense regularly. Only enter game servers: a server that also delivers downloads would get them prioritized as well.')?></span></div>
		</div>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('4b. Matching: game networks (by publisher)')?> &rarr; <?=h(scg_role_class($s, 'games'))?></h2></div>
	<div class="panel-body">
		<p class="help-block"><?=scg_t('Publishers that run their game servers in their own network (autonomous system). The address ranges are loaded as a URL table alias and refreshed daily. Only UDP except port 443 is matched, because downloads use TCP or QUIC &ndash; Valve, for example, also delivers Steam downloads from the same network.')?></p>
		<div class="row">
		<?php foreach (scg_gamenet_presets() as $k => $d): ?>
			<div class="col-sm-4"><label><input type="checkbox" name="gamenets[]" value="<?=h($k)?>" <?=in_array($k, (array)$s['gamenets']) ? 'checked' : ''?>> <?=h($d['label'])?> <small class="text-muted">AS<?=h(implode(', AS', $d['asn']))?></small></label></div>
		<?php endforeach; ?>
		</div>
		<div class="row" style="margin-top:8px">
			<div class="col-sm-3"><label><?=scg_t('Additional AS numbers')?></label></div>
			<div class="col-sm-9"><input class="form-control" type="text" name="gamenets_extra" placeholder="<?=h(scg_t('e.g. AS12345 AS67890'))?>" value="<?=h($s['gamenets_extra'])?>"></div>
		</div>
		<div class="row" style="margin-top:8px">
			<div class="col-sm-3"><label><?=scg_t('Source of the address lists')?></label></div>
			<div class="col-sm-9"><input class="form-control" type="text" name="asn_url" value="<?=h($s['asn_url'])?>">
			<span class="help-block"><?=scg_t('URL that returns one network (CIDR) per line for an AS number; %%s is replaced by the number. pfSense must be able to reach it.', '')?></span></div>
		</div>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('5. Matching: peer-to-peer')?> &rarr; <?=h(scg_role_class($s, 'p2p'))?>
		<label class="pull-right" style="font-weight:normal;margin:0"><input type="checkbox" class="scg-all" data-target="p2p[]"> <?=scg_t('All')?></label></h2></div>
	<div class="panel-body"><div class="row">
		<?php foreach (scg_p2p_all($s) as $k => $d): ?>
			<div class="col-sm-3"><label><input type="checkbox" name="p2p[]" value="<?=h($k)?>" <?=in_array((string)$k, (array)$s['p2p'], true) ? 'checked' : ''?>> <?=h(scg_label($d))?><?=tpl_mark($d)?></label></div>
		<?php endforeach; ?>
	</div></div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('6. Matching: other applications')?></h2></div>
	<div class="panel-body">
		<p class="help-block"><?=scg_t('As in the wizard (there H/D/L), freely selectable here. "- (qDefault)" creates no rule of its own.')?></p>
		<div class="row" style="margin-bottom:10px">
			<div class="col-sm-4"><select class="form-control input-sm" id="scg_bulk_class">
				<option value="">- (qDefault)</option>
				<?php foreach ($classes as $c => $d): if ($c == 'qDefault') continue; ?>
					<option value="<?=h($c)?>"><?=h($c)?></option>
				<?php endforeach; ?>
			</select></div>
			<div class="col-sm-8">
				<button type="button" class="btn btn-sm btn-default" id="scg_bulk_set"><?=scg_t('Set all to this class')?></button>
				<button type="button" class="btn btn-sm btn-default" id="scg_bulk_def"><?=scg_t('Defaults')?></button>
			</div>
		</div>
		<div class="row">
		<?php foreach (scg_others_all($s) as $k => $d): ?>
			<div class="col-sm-4" style="margin-bottom:6px">
				<div class="row">
					<div class="col-xs-6"><?=h(scg_label($d))?><?=tpl_mark($d)?></div>
					<div class="col-xs-6"><?=class_select("others[{$k}]", $s['others'][$k] ?? '', $classes)?></div>
				</div>
			</div>
		<?php endforeach; ?>
		</div>
	</div>
</div>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('7. Options')?></h2></div>
	<div class="panel-body">
		<div class="form-group">
			<label><?=scg_t('Local networks (never shaped, inter-VLAN traffic stays free)')?></label>
			<textarea class="form-control" rows="2" name="localnets"><?=h($s['localnets'])?></textarea>
			<span class="help-block"><?=scg_t('CIDR, separated by spaces. Add your own public IPv6 prefixes here, otherwise inter-VLAN IPv6 is shaped as well.')?></span>
		</div>
		<div class="form-group">
			<label><?=scg_t('Alias name')?></label>
			<input class="form-control" type="text" name="aliasname" value="<?=h($s['aliasname'])?>">
		</div>
		<label><input type="checkbox" name="srcports" value="1" <?=!empty($s['srcports']) ? 'checked' : ''?>> <?=scg_t('Also match source port (like the wizard\'s "both", doubles the number of rules)')?></label>
		<br>
		<label><input type="checkbox" name="inbound" value="1" <?=!empty($s['inbound']) ? 'checked' : ''?>> <?=scg_t('Shape connections started from the internet (port forwards)')?></label>
		<span class="help-block" style="margin-top:0"><?=scg_t('A port forward (or any connection from the internet to a host in a shaped interface) bypasses the interface rules. Adds one floating match rule per interface on the interfaces with a gateway (direction in, destination = the interface\'s network), which puts these connections into the qDefault queues of the interface.')?></span>
		<?php if (scg_upnp_enabled()): ?>
		<div class="alert alert-warning" style="margin:0 0 8px;padding:6px 10px"><?=scg_t('UPnP IGD & PCP is enabled. Ports that programs open through it skip all filter rules, so connections from the internet through these ports are never shaped (Limiter Live lists them). To keep a host shaped, deny it in the ACL entries of Services > UPnP IGD & PCP, for example "deny 1024-65535 192.168.0.10/32 1024-65535"; the program then uses outgoing connections, which are shaped.')?></div>
		<?php endif; ?>
		<?php $rdrp = scg_rdr_pass_rules(); if ($rdrp): ?>
		<div class="alert alert-warning" style="margin:0 0 8px;padding:6px 10px"><?=scg_t('These port forwards use "Filter rule association: Pass". pf skips all filter rules for them, so they are never shaped. To shape them, edit the port forward and choose "Add associated filter rule":')?> <?=h(implode(', ', $rdrp))?></div>
		<?php endif; ?>
		<label><input type="checkbox" name="latprobe" value="1" <?=!empty($s['latprobe']) ? 'checked' : ''?>> <?=scg_t('Measure latency per interface (Limiter Live)')?></label>
		<div class="form-inline" style="margin:4px 0 0 20px">
			<label for="scg_latclass" style="font-weight:normal"><?=scg_t('through the queue')?></label>
			<select class="form-control input-sm" name="latclass" id="scg_latclass">
				<?php $lcls = scg_latprobe_class($s); foreach ($classes as $c => $d): ?>
				<option value="<?=h($c)?>" <?=$c == $lcls ? 'selected' : ''?>><?=h($c)?> (<?=h($s['classes'][$c]['weight'] ?? $d['weight'])?>)</option>
				<?php endforeach; ?>
			</select>
		</div>
		<span class="help-block"><?=scg_t('Shows whether interfaces with a higher weight really get a lower latency under load. Adds one floating match rule per interface on the interfaces with a gateway (ICMP from pfSense itself, marked with its own DSCP value). The Autorate service then sends about 5 pings per second per interface to the Autorate ping targets. Needs Autorate or its latency measurement to be enabled.')?>
			<?=scg_t('The queue decides what the measurement shows: an interactive or real-time class shows the latency that prioritized traffic gets on each interface (default: the interactive class), qDefault shows what ordinary traffic gets.')?></span>
	</div>
</div>

<input type="hidden" name="act" id="scg_act" value="save">
<nav class="action-buttons">
	<button type="submit" class="btn btn-default" onclick="document.getElementById('scg_act').value='save'"><i class="fa-solid fa-save"></i> <?=scg_t('Save')?></button>
	<button type="submit" class="btn btn-info" onclick="document.getElementById('scg_act').value='preview'"><i class="fa-solid fa-eye"></i> <?=scg_t('Preview')?></button>
	<button type="submit" class="btn btn-primary" onclick="document.getElementById('scg_act').value='generate'"><i class="fa-solid fa-play"></i> <?=scg_t('Generate / Update')?></button>
	<button type="submit" class="btn btn-danger" onclick="if(!confirm(<?=h(json_encode(scg_t('Remove all queues, rules and the alias created by the generator?')))?>))return false;document.getElementById('scg_act').value='remove'"><i class="fa-solid fa-trash-can"></i> <?=scg_t('Remove generated objects')?></button>
</nav>
</form>

<div class="panel panel-default">
	<div class="panel-heading"><h2 class="panel-title"><?=scg_t('Templates: games, applications, peer-to-peer')?></h2></div>
	<div class="panel-body">
		<p class="help-block"><?=scg_t('Add a game or application later without a package update: import a template file (JSON, e.g. Fortnite.json). Imported games and peer-to-peer entries are selected right away, applications get the class of their role. Examples: folder templates/ in the project repository; "Export all" writes the built-in entries as templates to copy from.')?></p>
		<form method="post" action="firewall_shaper_classgen.php" enctype="multipart/form-data" class="form-inline">
			<input type="hidden" name="act" value="tplimport">
			<input type="file" name="tplfiles[]" accept=".json,application/json" multiple class="form-control">
			<label style="font-weight:normal;margin:0 10px"><input type="checkbox" name="tplreplace" value="1"> <?=scg_t('Replace templates with the same id')?></label>
			<button type="submit" class="btn btn-sm btn-primary"><i class="fa-solid fa-upload"></i> <?=scg_t('Import templates')?></button>
			<a class="btn btn-sm btn-default" href="?tplexport=all"><i class="fa-solid fa-download"></i> <?=scg_t('Export all')?></a>
		</form>
		<?php $tpls = (array)($s['templates'] ?? array()); if ($tpls): ?>
		<table class="table table-condensed table-striped" style="margin-top:10px">
			<thead><tr><th><?=scg_t('Template')?></th><th>id</th><th><?=scg_t('Type')?></th><th><?=scg_t('Role')?></th><th><?=scg_t('Ports')?></th><th></th></tr></thead>
			<tbody>
			<?php foreach ($tpls as $tid => $t): ?>
				<tr>
					<td><?=h($t['label'])?><?=($t['note'] ?? '') !== '' ? '<br><small class="text-muted">' . h($t['note']) . '</small>' : ''?></td>
					<td><code><?=h($tid)?></code></td>
					<td><?=h(scg_t(array('game' => 'Game', 'app' => 'Application', 'p2p' => 'Peer-to-peer')[$t['kind']] ?? $t['kind']))?></td>
					<td><?=h($t['role'])?> &rarr; <?=h(scg_role_class($s, $t['role']))?></td>
					<td><small><?=h(implode(', ', array_map(function ($e) { return $e['proto'] . ' ' . $e['ports'] . (($e['side'] ?? 'dst') !== 'dst' ? ' (' . $e['side'] . ')' : ''); }, (array)$t['entries'])))?><?=!empty($t['asns']) ? '<br>AS' . h(implode(', AS', $t['asns'])) : ''?></small></td>
					<td style="white-space:nowrap">
						<a class="btn btn-xs btn-default" href="?tplexport=<?=h(urlencode((string)$tid))?>"><i class="fa-solid fa-download"></i> <?=scg_t('Export')?></a>
						<form method="post" action="firewall_shaper_classgen.php" style="display:inline" onsubmit="return confirm(<?=h(json_encode(scg_t('Remove this template? Its rules disappear with the next "Generate / Update".')))?>)">
							<input type="hidden" name="act" value="tplremove"><input type="hidden" name="tplid" value="<?=h($tid)?>">
							<button type="submit" class="btn btn-xs btn-danger"><i class="fa-solid fa-trash-can"></i> <?=scg_t('Remove')?></button>
						</form>
					</td>
				</tr>
			<?php endforeach; ?>
			</tbody>
		</table>
		<?php endif; ?>
	</div>
</div>

<?php
$scg_defaults = array();
foreach (scg_others_all($s) as $k => $d) {
	$scg_defaults[$k] = $d['def'] === '' ? '' : scg_role_class($s, $d['def']);
}
?>
<style>.scg-hot { color: #ff5c5c !important; font-weight: 600; }</style>
<script type="text/javascript">
//<![CDATA[
events.push(function() {
	/* Alias autocomplete as in the firewall rules */
	var addressarray = <?=json_encode(scg_alias_names())?>;
	if ($.fn.autocomplete) {
		$('input[name="voip_address"], input[name="penalty"]').autocomplete({ source: addressarray });
	}

	/* "All" toggles for games / P2P */
	function syncAll(box) {
		var t = $('input[name="' + $(box).data('target') + '"]');
		$(box).prop('checked', t.length > 0 && t.filter(':checked').length == t.length);
	}
	$('.scg-all').each(function() {
		var box = this;
		syncAll(box);
		$('input[name="' + $(box).data('target') + '"]').on('change', function() { syncAll(box); });
		$(box).on('click', function(e) {
			e.stopPropagation();
			$('input[name="' + $(box).data('target') + '"]').prop('checked', $(box).prop('checked'));
		});
	});

	/* Schema-Wechsel: sofort speichern, damit die umgerechneten Klassen angezeigt werden */
	$('#scg_scheme').on('change', function() {
		if (confirm(<?=json_encode(scg_t('Switch the class scheme? Classes and application assignments are converted and saved; nothing is generated until you click "Generate / Update".'))?>)) {
			$('#scg_act').val('save');
			this.form.submit();
		} else {
			$(this).val(<?=json_encode(scg_scheme($s))?>);
		}
	});

	/* Shaping-Modus wechseln: sofort speichern, damit die passende Tabelle erscheint */
	$('.scg-mode').on('change', function() {
		if (confirm(<?=json_encode(scg_t('Switch the shaping mode? The setting is saved; nothing is generated until you click "Generate / Update". Afterwards reset the firewall states once.'))?>)) {
			$('#scg_act').val('save');
			this.form.submit();
		} else {
			$('.scg-mode[value="' + <?=json_encode($gwmode ? 'gateway' : 'single')?> + '"]').prop('checked', true);
		}
	});

	/* VPN-Gateway folgt einer Gruppe: Upload-Auswahl durch "now: ..." ersetzen */
	$('select.scg-gwsel[name^="gw_down["]').on('change', function() {
		var opt = $(this).find('option:selected'), row = $(this).closest('tr');
		var fol = String($(this).val()).indexOf('follow:') === 0;
		row.find('.scg-gwup').toggle(!fol);
		row.find('.scg-gwnow').text(fol ? opt.data('now') : '').toggle(fol);
	});

	/* Bulk actions for other applications */
	var scgDefaults = <?=json_encode($scg_defaults)?>;
	$('#scg_bulk_set').on('click', function() {
		var v = $('#scg_bulk_class').val();
		$('select[name^="others["]').val(v);
	});
	$('#scg_bulk_def').on('click', function() {
		$.each(scgDefaults, function(k, v) {
			$('select[name="others[' + k + ']"]').val(v);
		});
	});
});
//]]>
</script>
<?php include("foot.inc"); ?>
