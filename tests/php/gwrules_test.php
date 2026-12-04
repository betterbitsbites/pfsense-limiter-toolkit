<?php
/* 0.7.0 part A: tags on interface rules, queues per limiter pair, gateway rules, follow, probes, apply/remove, mode switch, prefill */
require __DIR__ . '/_boot.php';
global $config;
$log = dirname(SCG_CONNS_SNAP) . '/pfctl.log';
@unlink($log);
@unlink(SCG_GW_FOLLOW);
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
		array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');

function gw_rules($rules, $gw = null) {
	return array_values(array_filter($rules, function($r) use ($gw) {
		return strpos($r['descr'] ?? '', SCG_RTAG3) === 0 && ($gw === null || in_array($gw, explode(',', (string)($r['scg_gw'] ?? '')), true));
	}));
}
function if_rules($rules) {
	return array_values(array_filter($rules, function($r) { return scg_is_generated_rule($r) && ($r['direction'] ?? '') === 'in' && !isset($r['destination']['network']); }));
}
function inbound_rules($rules) {
	return array_values(array_filter($rules, function($r) { return scg_is_generated_rule($r) && ($r['direction'] ?? '') === 'in' && isset($r['destination']['network']); }));
}
function probe_rules($rules) {
	return array_values(array_filter($rules, function($r) { return scg_is_generated_rule($r) && !empty($r['dscp']); }));
}
function quiet($f) { ob_start(); $r = $f(); ob_end_clean(); return $r; }

$s = scg_default_settings('simple');
$s['vlans'] = array(
	array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'),
	array('if' => 'opt2', 'enable' => true, 'tag' => 'GUEST', 'factor' => 0.2, 'down' => 'LimDown', 'up' => 'LimUp'),
	array('if' => 'opt1', 'enable' => false, 'tag' => 'IOT', 'factor' => 0.5, 'down' => 'LimDown', 'up' => 'LimUp'),
);
$single = $s;
$s['mode'] = 'gateway';
$s['gw'] = array(
	'GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'),
);

/* single mode: no tags, no gateway rules */
$p = scg_build_plan($single);
$tagged = array_filter($p['rules'], function($r) { return isset($r['tag']) || isset($r['tagged']); });
check(!$tagged && !gw_rules($p['rules']) && $p['queues'][0]['name'] === 'D_LAN_' . array_keys(scg_classes('simple'))[0], 'single mode: pipes on the interface rules, no tags');

/* plan in gateway mode */
$p = scg_build_plan($s);
$nq = count($p['queues']);
check($nq == 2 * 4 * 2 * 2, "queues: 2 interfaces x 4 classes x 2 pairs x 2 directions ($nq)");
$q = array();
foreach ($p['queues'] as $x) {
	$q[$x['name']] = $x;
}
check(($q['D1_LAN_qDefault']['pipe'] ?? '') === 'LimDown' && ($q['U1_LAN_qDefault']['pipe'] ?? '') === 'LimUp' &&
	($q['D2_GUEST_qBulk']['pipe'] ?? '') === 'Backup_Down' && ($q['U2_GUEST_qBulk']['pipe'] ?? '') === 'Backup_Up', 'queues D<n>_/U<n>_ under the limiters of each pair');
check($q['D1_LAN_qDefault']['description'] === '[SCG] LAN qDefault Download' && $q['U2_GUEST_qBulk']['description'] === '[SCG] GUEST qBulk Upload' &&
	$q['D1_LAN_qDefault']['weight'] == $q['D2_LAN_qDefault']['weight'] && $q['D1_GUEST_qRealtime']['weight'] == 20, 'queue descriptions and weights as in single mode');
$ir = if_rules($p['rules']);
$ok = count($ir) > 0;
foreach ($ir as $r) {
	$ok = $ok && !isset($r['dnpipe']) && !isset($r['pdnpipe']) && preg_match('/^SCG_(LAN|GUEST)_q[A-Za-z]+$/', $r['tag'] ?? '') &&
		strpos($r['descr'], 'SCG Pipe U/D_') === 0 && strpos($r['descr'], 'U/D_' . substr($r['tag'], 4)) !== false;
}
check($ok, 'interface rules set the pf tag instead of pipes (' . count($ir) . ' rules)');
/* Issue #19: connections from the internet, one rule per gateway and interface, with that gateway's queues */
$ib = inbound_rules($p['rules']);
$ok = count($ib) > 0;
foreach ($ib as $r) {
	$ok = $ok && !empty($r['scg_gw']) && preg_match('/^D(\d+)_(LAN|GUEST)_qDefault$/', $r['dnpipe'], $m1) && preg_match('/^U(\d+)_/', $r['pdnpipe'], $m2) &&
		$m1[1] === $m2[1] && in_array($r['destination']['network'], array('lan', 'opt2'), true) && empty($r['tag']);
}
check($ok, 'inbound rules: in on the gateway, destination = interface network, D<n>/U<n> qDefault (' . count($ib) . ' rules)');
check($ir[0]['tag'] === 'SCG_LAN_qDefault' && $ir[0]['interface'] === 'lan', 'catch-all of LAN tags SCG_LAN_qDefault');
$gr = gw_rules($p['rules']);
check(count($gr) == 2 * 2 * 4, 'gateway rules: 2 gateway sets (WAN+VPN share pair 1, issue #32) x 2 interfaces x 4 classes (' . count($gr) . ')');
$w = gw_rules($p['rules'], 'GW_WAN');
$r = $w[0];
check($r['type'] === 'match' && $r['direction'] === 'out' && $r['interface'] === 'wan,opt5' && $r['floating'] === 'yes' && $r['ipprotocol'] === 'inet' &&
	$r['tagged'] === 'SCG_LAN_qRealtime' && $r['dnpipe'] === 'U1_LAN_qRealtime' && $r['pdnpipe'] === 'D1_LAN_qRealtime',
	'gateway rule: match out on the interfaces of the set, tagged -> U1/D1 (' . json_encode(array($r['interface'], $r['tagged'], $r['dnpipe'], $r['pdnpipe'])) . ')');
check($r['descr'] === 'SCG Gate GW_WAN+1 LAN_qRealtime' && $r['scg_gw'] === 'GW_WAN,GW_VPN' && scg_is_generated_rule(array('descr' => $r['descr'])), 'gateway rule description is a marker: ' . $r['descr']);
$l = gw_rules($p['rules'], 'GW_LTE');
check($l[0]['interface'] === 'opt3' && $l[0]['dnpipe'] === 'U2_LAN_qRealtime' && $l[0]['pdnpipe'] === 'D2_LAN_qRealtime', 'backup gateway uses pair 2');
$v = gw_rules($p['rules'], 'GW_VPN');
check(count($v) == 8 && $v[0]['interface'] === 'wan,opt5' && $v[0]['dnpipe'] === 'U1_LAN_qRealtime' && $p['follow'] === array('GW_VPN' => 1), 'VPN follows the active member (pair 1)');
$d = scg_gw_rule_descr('GW_A_VERY_LONG_GATEWAY_NAME_FOR_TESTS', 'ABCDEFGHIJ', 'qInteractive');
check(strlen($d) <= SCG_DESCR_MAX && strpos($d, 'SCG Gate GW_A_VERY') === 0 && substr($d, -24) === ' ABCDEFGHIJ_qInteractive', 'long gateway names are shortened: ' . $d);
$ok = true;
foreach ($p['rules'] as $x) {
	$ok = $ok && strlen($x['descr']) <= SCG_DESCR_MAX && scg_is_generated_rule($x);
}
check($ok, 'all rule descriptions <= 52 chars and marked');
$down = array('GW_WAN' => 'down', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
$p2 = scg_build_plan($s, $down);
check(gw_rules($p2['rules'], 'GW_VPN')[0]['dnpipe'] === 'U2_LAN_qRealtime' && $p2['follow'] === array('GW_VPN' => 2), 'WAN down: VPN rules use pair 2');
$p3 = scg_build_plan($s, array('GW_WAN' => 'down', 'GW_LTE' => 'down'));
check(!gw_rules($p3['rules'], 'GW_VPN') && $p3['follow'] === array('GW_VPN' => null) && count($p3['notes']) == 1, 'no active member: no VPN rules, with a note');
$nolim = $s;
$nolim['gw']['GW_LTE'] = array('down' => '', 'up' => '', 'cap' => false, 'follow' => '');
check(count(scg_build_plan($nolim)['queues']) == 32 / 2 && !gw_rules(scg_build_plan($nolim)['rules'], 'GW_LTE'), 'gateway without limiters: no pair, no rules');

/* probes in gateway mode */
$s['latprobe'] = true;
$p = scg_build_plan($s);
$pr = probe_rules($p['rules']);
check(count($pr) == 2 * 2, 'one probe rule per gateway set and shaped interface (' . count($pr) . ')');
$by = array();
foreach ($pr as $x) {
	foreach (explode(',', $x['scg_gw']) as $o) {
		$by[$o . '/' . substr($x['dnpipe'], 3)] = $x;
	}
}
check(($by['GW_WAN/LAN_qInteractive']['interface'] ?? '') === 'wan,opt5' && $by['GW_WAN/LAN_qInteractive']['dnpipe'] === 'U1_LAN_qInteractive' &&
	$by['GW_LTE/LAN_qInteractive']['pdnpipe'] === 'D2_LAN_qInteractive' && $by['GW_VPN/GUEST_qInteractive']['interface'] === 'wan,opt5', 'probe rules use the queues of their gateway pair');
check($by['GW_WAN/LAN_qInteractive']['dscp'] === $by['GW_LTE/LAN_qInteractive']['dscp'] && $by['GW_WAN/LAN_qInteractive']['dscp'] !== $by['GW_WAN/GUEST_qInteractive']['dscp'],
	'same DSCP per interface on all gateways');
check(array_slice($p['rules'], -4) == $pr, 'probe rules at the end of the block');

/* validation: no interface limiters needed in gateway mode */
$e = array();
$sv = $s;
foreach ($sv['vlans'] as $i => $x) {
	$sv['vlans'][$i]['down'] = $sv['vlans'][$i]['up'] = '';
}
scg_validate($sv, $e);
check(!$e, 'validation: interface limiters not required in gateway mode (' . implode(' | ', $e) . ')');
$e = array();
scg_validate(array_merge($sv, array('mode' => 'single')), $e);
check(count($e) == 4, 'single mode still requires them (' . count($e) . ' errors)');

/* apply single first, then switch to gateway */
$e = array(); $m = array();
check(quiet(function() use ($single, &$e, &$m) { return scg_apply($single, $e, $m); }), 'apply single: ' . implode(' | ', $e));
$e = array(); $m = array();
$ok = quiet(function() use ($s, &$e, &$m) { return scg_apply($s, $e, $m); });
check($ok, 'apply gateway mode: ' . implode(' | ', $e));
check((bool)preg_grep('/queues were renamed or removed/', $m), 'switch single -> gateway asks for a state reset');
$cq = array();
foreach (scg_cfg_get('dnshaper/queue') as $pp) {
	foreach ((array)($pp['queue'] ?? array()) as $x) {
		$cq[$x['name']] = $pp['name'];
	}
}
check(($cq['D1_LAN_qDefault'] ?? '') === 'LimDown' && ($cq['U2_GUEST_qBulk'] ?? '') === 'Backup_Up' && !isset($cq['D_LAN_qDefault']) && count($cq) == 32,
	'config: pair queues created, old single queues removed (' . count($cq) . ')');
$cr = scg_cfg_get('filter/rule');
check(count(gw_rules($cr)) == 16 && count(probe_rules($cr)) == 4 && !array_filter(if_rules($cr), function($r) { return isset($r['dnpipe']); }), 'config: gateway rules, probes and tagging interface rules');
$fl = array_values(array_filter($cr, function($r) { return !empty($r['floating']); }));
check(scg_leading_generated_floating($fl) == count(array_filter($fl, 'scg_is_generated_rule')) && end($cr)['descr'] === 'Default allow', 'generated rules at the top, own rule kept');
check(scg_gw_follow_read() === array('GW_VPN' => 1), 'follow file: ' . @file_get_contents(SCG_GW_FOLLOW));
$ch = scg_latprobe_channels();
check(count($ch) == 2 && $ch[0]['tag'] === 'LAN' && $ch[0]['if'] === 'lan' && $ch[1]['tag'] === 'GUEST' && $ch[0]['class'] === 'qInteractive' &&
	$ch[0]['gw'] === 'GW_WAN' && $ch[0]['gws'] === array('GW_WAN', 'GW_VPN', 'GW_LTE'), 'probe channels from U<n>_ rules: ' . json_encode($ch));

/* follow refresh */
$before = scg_cfg_get('filter/rule');
check(quiet(function() { return scg_gw_follow_refresh(); }) === array(), 'refresh without change: nothing');
check(!file_exists($log) || strpos(file_get_contents($log), '-Fs') === false, 'no state reset without change');
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'down';
$out = quiet(function() { return scg_gw_follow_refresh(); });
check($out === array('GW_VPN'), 'WAN down: VPN gateway rules rewritten (' . json_encode($out) . ')');
$after = scg_cfg_get('filter/rule');
$va = array_merge(gw_rules($after, 'GW_VPN'), array_values(array_filter(probe_rules($after), function($r) { return in_array('GW_VPN', explode(',', $r['scg_gw']), true); })));
$ok = count($va) == 10;
foreach ($va as $x) {
	$ok = $ok && strpos($x['dnpipe'], 'U2_') === 0 && strpos($x['pdnpipe'], 'D2_') === 0 && $x['interface'] === 'opt5,opt3' && $x['scg_gw'] === 'GW_VPN,GW_LTE';
}
check($ok && count($after) == count($before), 'VPN rules and probes now use pair 2, rule count unchanged');
$wt = function($rules, $gw) { return array_map(function($r) { return $r['tracker']; }, gw_rules($rules, $gw)); };
$nif = count(if_rules($before));
check($nif > 0 && array_slice($before, 0, $nif) == array_slice($after, 0, $nif), 'interface rules unchanged (trackers kept)');
check(gw_rules($after, 'GW_WAN')[0]['interface'] === 'wan' && gw_rules($after, 'GW_WAN')[0]['dnpipe'] === 'U1_LAN_qRealtime', 'set split: WAN keeps pair 1 alone');
check(!array_intersect($wt($before, 'GW_VPN'), $wt($after, 'GW_VPN')), 'rewritten rules get new trackers');
$fl = array_values(array_filter($after, function($r) { return !empty($r['floating']); }));
check(scg_leading_generated_floating($fl) == count(array_filter($fl, 'scg_is_generated_rule')), 'still at the top of the floating list');
check(file_exists($log) && strpos(file_get_contents($log), '-i ovpnc1 -Fs') !== false, 'states of the tunnel interface reset');
check(scg_gw_follow_read() === array('GW_VPN' => 2), 'follow file updated');
check(quiet(function() { return scg_gw_follow_refresh(); }) === array(), 'second refresh: nothing');
$GLOBALS['FAKE_GWSTATUS']['GW_LTE'] = 'down';
check(quiet(function() { return scg_gw_follow_refresh(); }) === array() && scg_gw_follow_read() === array('GW_VPN' => 2), 'all members down: rules kept');
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
check(quiet(function() { return scg_gw_follow_refresh(); }) === array('GW_VPN') && gw_rules(scg_cfg_get('filter/rule'), 'GW_VPN')[0]['dnpipe'] === 'U1_LAN_qRealtime', 'WAN back: pair 1 again');

/* switch back to single */
$e = array(); $m = array();
check(quiet(function() use ($single, &$e, &$m) { return scg_apply($single, $e, $m); }), 'apply single again: ' . implode(' | ', $e));
$cr = scg_cfg_get('filter/rule');
$names = array();
foreach (scg_cfg_get('dnshaper/queue') as $pp) {
	foreach ((array)($pp['queue'] ?? array()) as $x) {
		$names[] = $x['name'];
	}
}
check(!gw_rules($cr) && !preg_grep('/^[DU]\d/', $names) && in_array('D_LAN_qDefault', $names) && !file_exists(SCG_GW_FOLLOW) &&
	(bool)preg_grep('/queues were renamed or removed/', $m), 'gateway -> single: pair queues and gateway rules removed, state reset message');
check(quiet(function() { return scg_gw_follow_refresh(); }) === array(), 'refresh in single mode: nothing');

/* remove all in gateway mode */
quiet(function() use ($s) { $e = array(); $m = array(); return scg_apply($s, $e, $m); });
$m = array();
quiet(function() use (&$m) { return scg_remove_all($m); });
$left = 0;
foreach (scg_cfg_get('dnshaper/queue') as $pp) {
	foreach ((array)($pp['queue'] ?? array()) as $x) {
		$left += scg_is_generated_queue($x) ? 1 : 0;
	}
}
check($left == 0 && !array_filter(scg_cfg_get('filter/rule'), 'scg_is_generated_rule') && !file_exists(SCG_GW_FOLLOW), 'remove: gateway-mode queues, rules and follow file gone');

/* no gateway with limiters */
$e = array(); $m = array();
$none = $s;
$none['gw'] = array();
check(!quiet(function() use ($none, &$e, &$m) { return scg_apply($none, $e, $m); }) && $e === array('No gateway has limiters - nothing to generate.'), 'no pair: clear error');

/* prefill */
$pf = $single;
$pf['vlans'][] = array('if' => 'opt3', 'enable' => true, 'tag' => 'DMZ', 'factor' => 0.2, 'down' => 'Backup_Down', 'up' => 'Backup_Up');
$g = scg_gw_prefill($pf);
check($g['GW_WAN'] === array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => '') &&
	$g['GW_VPN'] === array('down' => '', 'up' => '', 'cap' => false, 'follow' => '') && $g['GW_LTE']['down'] === '', 'prefill: default gateway gets the most used limiters, VPN not shaped');
$config['gateways']['gateway_item'][0]['defaultgw'] = false;
$config['gateways']['defaultgw4'] = 'GRP_FAILOVER';
$g = scg_gw_prefill($pf);
check($g['GW_WAN']['down'] === 'LimDown' && $g['GW_LTE']['down'] === '', 'prefill: default gateway group -> its tier 1 member');
unset($config['gateways']['defaultgw4']);
$g = scg_gw_prefill(array_merge($pf, array('vlans' => array())));
check($g['GW_WAN']['down'] === '' && count($g) == 3, 'prefill without interface limiters: all empty');

unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
@unlink(SCG_GW_FOLLOW);
