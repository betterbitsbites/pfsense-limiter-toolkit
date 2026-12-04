<?php
/* Issue #35: orphaned objects of deleted interfaces/gateways */
require __DIR__ . '/_boot.php';
global $config;
$savedrules = $config['filter']['rule'] ?? null;
$savedq = $config['dnshaper']['queue'];
$savedset = scg_cfg_get(SCG_CFG, '');
$run = function($f) { ob_start(); $r = $f(); ob_end_clean(); return $r; };

$s = scg_default_settings('simple');
$s['vlans'] = array(
	array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'prio' => 'high', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'),
	array('if' => 'opt1', 'enable' => true, 'tag' => 'IOT', 'prio' => 'low', 'factor' => 0.2, 'down' => 'LimDown', 'up' => 'LimUp'),
);
$on = 0;
foreach ($s['vlans'] as $i => $v) {
	if (!empty($v['enable'])) {
		$on++;
	}
}
check($on > 0, 'test setup: interfaces enabled');
$e = $m = array();
check($run(function() use ($s, &$e, &$m) { return scg_apply($s, $e, $m); }), 'generate');
$s = scg_load_settings();
check(scg_orphans($s)['rules'] + scg_orphans($s)['queues'] == 0, 'nothing orphaned after generate');

/* an interface that was deleted in pfSense: settings entry, rule and queues remain */
$live = null;
foreach ($s['vlans'] as $v) {
	if (!empty($v['enable'])) {
		$live = $v;
		break;
	}
}
$s['vlans'][] = array('if' => 'opt9', 'enable' => true, 'tag' => 'GONE', 'prio' => 'mid', 'factor' => 0.5, 'down' => $live['down'], 'up' => $live['up']);
scg_store_settings($s);
$plan = scg_build_plan($s);
$bad = array_filter($plan['rules'], function($r) { return strpos($r['interface'], 'opt9') !== false || strpos($r['descr'], 'GONE') !== false; });
check(!$bad, 'plan never builds rules for a deleted interface');

$rules = scg_cfg_get('filter/rule', array());
$tr = array();
foreach ($rules as $r) {
	if (scg_is_generated_rule($r)) {
		$tr[] = $r['tracker'] ?? '';
	}
}
$o1 = $rules[0];
$o1['interface'] = 'opt9';
$o1['descr'] = str_replace($live['tag'], 'GONE', $o1['descr']);
$o1['dnpipe'] = 'U_GONE_qDefault';
$o1['pdnpipe'] = 'D_GONE_qDefault';
$o1['tracker'] = '999';
$o2 = $rules[0];
$o2['interface'] = 'wan';
$o2['destination'] = array('network' => 'opt9');
$o2['tracker'] = '998';
array_unshift($rules, $o1, $o2);
scg_cfg_set('filter/rule', $rules);
$pipes = scg_cfg_get('dnshaper/queue', array());
foreach ($pipes as $i => $p) {
	if (($p['name'] ?? '') === $live['down']) {
		$pipes[$i]['queue'][] = array('name' => 'D_GONE_qDefault', 'number' => '90', 'weight' => '10', 'description' => SCG_QTAG . ' GONE qDefault Download', 'enabled' => 'on');
	}
}
scg_cfg_set('dnshaper/queue', $pipes);

$o = scg_orphans($s);
check($o['rules'] == 2 && $o['queues'] == 1 && isset($o['ifs']['opt9']) && $o['deadtags'] === array('GONE'),
	'detected: 2 rules, 1 queue of deleted interface (' . json_encode(array($o['rules'], $o['queues'])) . ')');

$e = $m = array();
check($run(function() use (&$s, &$e, &$m) { return scg_remove_orphans($s, $e, $m); }) && !$e, 'remove orphaned objects');
$s = scg_load_settings();
$o = scg_orphans($s);
check($o['rules'] + $o['queues'] + $o['settings'] == 0, 'nothing orphaned afterwards');
$tr2 = array();
foreach (scg_cfg_get('filter/rule', array()) as $r) {
	if (scg_is_generated_rule($r)) {
		$tr2[] = $r['tracker'] ?? '';
	}
}
sort($tr); sort($tr2);
check($tr === $tr2, 'other generated rules keep their tracker IDs');
$names = array();
foreach (scg_cfg_get('dnshaper/queue', array()) as $p) {
	foreach ((array)($p['queue'] ?? array()) as $q) {
		$names[] = $q['name'];
	}
}
check(!in_array('D_GONE_qDefault', $names, true) && count($names) > 0, 'orphaned queue removed, others kept');

/* deleted gateway in gateway mode */
check(scg_orphans(array('vlans' => array(), 'gw' => array('GW_DELETED' => array('down' => 'X_Down', 'up' => 'X_Up'))))['gws'] === array('GW_DELETED'), 'deleted gateway in settings detected');
$r = array('type' => 'match', 'interface' => 'wan', 'descr' => SCG_RTAG3 . 'GW_DELETED T_qDefault', 'scg' => 'yes', 'scg_gw' => 'GW_DELETED');
check(scg_rule_orphaned($r, scg_if_existing(), scg_gw_existing(), array()), 'gateway rule of a deleted gateway is orphaned');
$r['scg_gw'] = SCG_GW_DEFAULT;
check(!scg_rule_orphaned($r, scg_if_existing(), scg_gw_existing(), array()), 'default-gateway follower is not orphaned');

/* follow refresh (Autorate service): deleted gateway and interface are skipped, never built again */
@unlink(SCG_GW_FOLLOW);
$savedgws = $config['gateways'] ?? null;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN2', 'interface' => 'opt1', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online', 'GW_VPN2' => 'online');
$g = scg_default_settings('simple');
$g['mode'] = 'gateway';
$g['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'));
$g['gw'] = array(
	'GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => false, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'),
	'GW_VPN2' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'),
);
$e = $m = array();
check($run(function() use ($g, &$e, &$m) { return scg_apply($g, $e, $m); }), 'gateway mode: generate with two followers');
$byvpn2 = function() {
	return array_values(array_filter(scg_cfg_get('filter/rule', array()), function($r) {
		return scg_is_generated_rule($r) && (in_array('GW_VPN2', explode(',', (string)($r['scg_gw'] ?? '')), true) || in_array('opt1', explode(',', (string)($r['interface'] ?? '')), true));
	}));
};
check(count($byvpn2()) > 0 && isset(scg_gw_follow_read()['GW_VPN2']), 'test setup: GW_VPN2 has rules and is in the follow file');
/* GW_VPN2 and an interface are deleted in pfSense, settings still have them */
array_pop($config['gateways']['gateway_item']);
unset($GLOBALS['FAKE_GWSTATUS']['GW_VPN2']);
$g2 = scg_load_settings();
$g2['vlans'][] = array('if' => 'opt9', 'enable' => true, 'tag' => 'GONE', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp');
scg_store_settings($g2);
/* failover of the group */
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'down';
$out = $run(function() { return scg_gw_follow_refresh(); });
check($out === array('GW_VPN'), 'failover: only the existing follower is rewritten (' . json_encode($out) . ')');
check(!$byvpn2(), 'no rule for the deleted gateway after failover');
$gone = array_filter(scg_cfg_get('filter/rule', array()), function($r) { return strpos($r['descr'] ?? '', 'GONE') !== false || strpos((string)($r['interface'] ?? ''), 'opt9') !== false; });
check(!$gone, 'no rule for the deleted interface after failover');
check(!isset(scg_gw_follow_read()['GW_VPN2']) && scg_gw_follow_read()['GW_VPN'] == 2, 'follow file: deleted gateway dropped');
$o = scg_orphans(scg_load_settings());
check(in_array('GW_VPN2', $o['gws'], true) && isset($o['ifs']['opt9']), 'deleted gateway and interface still reported as orphaned');
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'online';
check($run(function() { return scg_gw_follow_refresh(); }) === array('GW_VPN') && !$byvpn2(), 'WAN back: still nothing for the deleted gateway');
if ($savedgws === null) { unset($config['gateways']); } else { $config['gateways'] = $savedgws; }
unset($GLOBALS['FAKE_GWSTATUS']);
@unlink(SCG_GW_FOLLOW);

if ($savedrules === null) { unset($config['filter']['rule']); } else { $config['filter']['rule'] = $savedrules; }
$config['dnshaper']['queue'] = $savedq;
scg_cfg_set(SCG_CFG, $savedset);
