<?php
/* 0.7.0 part C: Autorate per gateway (profiles, active gateway, own learned base, data cap, selection per gateway) */
require __DIR__ . '/_boot.php';
global $config;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_LTE', 'interface' => 'opt2', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
/* Limiter bandwidths = Autorate maximum per gateway (Backup 20/5, main 800/47) */
$config['dnshaper']['queue'][0]['bandwidth']['item'][0] = array('bw' => '20', 'bwscale' => 'Mb');
$config['dnshaper']['queue'][1]['bandwidth']['item'][0] = array('bw' => '5', 'bwscale' => 'Mb');
$s = scg_load_settings();
$s['mode'] = 'gateway';
$s['gw'] = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'));

/* Profiles: one per gateway with its own pair, prefilled from the single-mode values of the same limiters */
$a = scg_ar_settings();
$a['enable'] = true;
$a['down'] = array('pipe' => 'LimDown', 'min' => '80', 'base' => '800', 'max' => '800');
$a['up'] = array('pipe' => 'LimUp', 'min' => '1.5', 'base' => '22', 'max' => '45');
$a['gw'] = array();
$pr = scg_ar_gw_profiles($a, $s);
check(array_keys($pr) === array('GW_WAN', 'GW_LTE'), 'profiles only for gateways with their own pair (not the following VPN)');
check($pr['GW_WAN']['enable'] && $pr['GW_WAN']['down']['base'] === '800' && $pr['GW_WAN']['pair'] == 1 && !$pr['GW_WAN']['stored'],
	'profile prefilled from the single-mode values of the same limiters');
check(!$pr['GW_LTE']['enable'] && $pr['GW_LTE']['down']['min'] === '' && $pr['GW_LTE']['cap'] && $pr['GW_LTE']['pipes']['down'] === 'Backup_Down',
	'other pair: empty, off, with data cap flag and its limiters');
$a['gw']['GW_LTE'] = array('enable' => '1', 'down' => array('min' => 1, 'base' => 5, 'max' => 20), 'up' => array('min' => 0.5, 'base' => 2, 'max' => 5));
$pr = scg_ar_gw_profiles($a, $s);
check($pr['GW_LTE']['enable'] === true && $pr['GW_LTE']['down']['max'] === '20' && $pr['GW_LTE']['up']['max'] === '5' && $pr['GW_LTE']['stored'], 'stored profile normalized, maximum = limiter bandwidth');
$a2 = $a;
$a2['gw']['GW_LTE']['down']['max'] = 99;
$pr2 = scg_ar_gw_profiles($a2, $s);
check($pr2['GW_LTE']['down']['max'] === '20' && $pr2['GW_WAN']['up']['max'] === '47', 'stored maximum ignored, limiter bandwidth wins');

/* Validation */
$e = array();
scg_ar_validate($a, $e, $s);
check(!$e, 'valid profiles accepted: ' . implode(' | ', $e));
$b = $a;
$b['gw']['GW_LTE']['down'] = array('min' => '5', 'base' => '', 'max' => '20');
$e = array();
scg_ar_validate($b, $e, $s);
check(count($e) == 1 && strpos($e[0], 'GW_LTE, Download') === 0, 'incomplete direction rejected');
$b = $a;
$b['gw']['GW_LTE']['up'] = array('min' => '6', 'base' => '2', 'max' => '5');
$e = array();
scg_ar_validate($b, $e, $s);
check(count($e) == 1 && strpos($e[0], 'GW_LTE, Upload') === 0, 'minimum > base rejected');
$b = $a;
$b['gw']['GW_LTE']['up'] = array('min' => '-1', 'base' => '2', 'max' => '5');
$e = array();
scg_ar_validate($b, $e, $s);
check(count($e) == 1, 'negative value rejected');
$b = array_merge($a, array('gw' => array('GW_WAN' => array('enable' => true))));
$e = array();
scg_ar_validate($b, $e, $s);
check(count($e) == 2 && strpos($e[0], 'GW_WAN: Autorate is switched on') === 0 && strpos($e[1], 'at least one gateway') !== false,
	'profile on without values, and Autorate on without any usable profile');
$b = $a;
$b['gw'] = array('GW_WAN' => array('enable' => false), 'GW_LTE' => array('enable' => false));
$b['enable'] = false;
$e = array();
scg_ar_validate($b, $e, $s);
check(!$e, 'all profiles off with Autorate off is fine');

/* Active gateway */
check(scg_ar_gw_active($s, 'igb0') === 'GW_WAN' && scg_ar_gw_active($s, 'igb1.20') === 'GW_LTE', 'active gateway from the default route interface');
check(scg_ar_gw_active($s, 'ovpnc1') === 'GW_WAN', 'VPN as default route: active member of the followed group');
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'down';
check(scg_ar_gw_active($s, 'ovpnc1') === 'GW_LTE', 'followed group failed over: backup member');
$config['gateways']['defaultgw4'] = 'GRP_FAILOVER';
check(scg_ar_gw_active($s, null) === 'GW_LTE', 'no route: active member of the default gateway group');
unset($config['gateways']['defaultgw4']);
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'online';
check(scg_ar_gw_active($s, null) === 'GW_WAN', 'no route, no group: default gateway');

/* Switching gateways: own values, own learned base, other pairs untouched and restored */
$cfg = $a;
$cfg['reflectors'] = '192.0.2.1';
$cfg['learnbase'] = true;
$pr = scg_ar_gw_profiles($cfg, $s);
$gws = scg_gateways();
$ar = new SCGAutorate($cfg, array('learned' => array('down' => array('pipe' => 'LimDown', 'kbit' => 700000)),
	'learned_gw' => array('GW_WAN' => array('down' => 500000, 'up' => 18000)), 'refl_line' => array()), true);
check(!$ar->dirs, 'gateway mode: no directions before an active gateway is set');
$ar->resolve(array(1 => array('name' => 'Backup_Down'), 2 => array('name' => 'Backup_Up'), 3 => array('name' => 'LimDown'), 4 => array('name' => 'LimUp')));
$pipes = array(1 => array('bw' => 1, 'bytes' => 0), 2 => array('bw' => 1, 'bytes' => 0), 3 => array('bw' => 1, 'bytes' => 0), 4 => array('bw' => 1, 'bytes' => 0));
$rest = $ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 100.0);
check(!$rest && $ar->dirs['down']['pipe'] === 'LimDown' && $ar->dirs['down']['num'] == 3 && $ar->dirs['down']['shaper'] == 500000
	&& $ar->dirs['up']['shaper'] == 18000 && $ar->dirs['down']['max'] == 800000, 'GW_WAN active: its pair with its learned base');
$ap = $ar->tick(101.0, $pipes, array('down' => 0, 'up' => 0));
check(array_keys($ap) == array(3, 4), 'only the active pair is set');
$ar->dirs['down']['learned'] = 450000;
$rest = $ar->setGateway('GW_LTE', $pr['GW_LTE'], $gws['GW_LTE'], 200.0);
check($rest === array('LimDown', 'LimUp'), 'leaving GW_WAN: its limiters are restored');
check($ar->dirs['down']['pipe'] === 'Backup_Down' && $ar->dirs['down']['num'] == 1 && $ar->dirs['down']['shaper'] == 5000 && $ar->dirs['up']['max'] == 5000
	&& $ar->gwcap && $ar->gw['pair'] == 2, 'GW_LTE active: own pair, own values (no learned base yet), data cap');
$ap = $ar->tick(201.0, $pipes, array('down' => 0, 'up' => 0));
check(array_keys($ap) == array(1, 2), 'LTE pair set, main pair untouched');
$ar->dirs['down']['learned'] = 8000;
$mem = $ar->memory();
check($mem['learned_gw']['GW_WAN']['down'] == 450000 && $mem['learned_gw']['GW_LTE']['down'] == 8000 && $mem['learned']['down']['kbit'] == 700000,
	'memory: learned base per gateway, single-mode value kept');
$st = $ar->status('socket');
check($st['gwmode'] === true && $st['gwactive'] === 'GW_LTE' && $st['gwpair'] == 2 && $st['gwcap'] === true && $st['sleeping'] === false
	&& $st['gwlearned']->GW_LTE['down'] == 8000, 'status: gwmode, gwactive, gwpair, gwcap, sleeping, gwlearned');
$rest = $ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 300.0);
check($rest === array('Backup_Down', 'Backup_Up') && $ar->dirs['down']['shaper'] == 450000 && !$ar->gwcap, 'back on GW_WAN: own learned base again');
$rest = $ar->setGateway('GW_LTE', $pr['GW_LTE'], $gws['GW_LTE'], 400.0);
check($ar->dirs['down']['shaper'] == 8000, 'GW_LTE again: its own learned base');

/* Profile off: the pair is only measured */
$off = $pr['GW_LTE'];
$off['enable'] = false;
$ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 500.0);
$rest = $ar->setGateway('GW_LTE', $off, $gws['GW_LTE'], 600.0);
$ap = $ar->tick(601.0, $pipes, array('down' => 0, 'up' => 0));
check($rest === array('LimDown', 'LimUp') && !$ap && $ar->dirs['down']['state'] === 'gw_off' && $ar->dirs['down']['shaper'] == 20000,
	'profile off: limiters keep their configured bandwidth, state gw_off');
check(scg_ar_state_text('gw_off') !== 'gw_off', 'state text for gw_off');

/* Data cap: pings sleep after 30 s of idle line, wake at once on traffic */
check(scg_ar_cap_idle(array('down' => array(5, 500), 'up' => array(1, 500))) && !scg_ar_cap_idle(array('down' => array(20, 500), 'up' => array(1, 500)))
	&& !scg_ar_cap_idle(array('down' => array(600, 100000), 'up' => array(0, 100000))) && !scg_ar_cap_idle(array()),
	'idle = every direction < 2 % of the limit and < 0.5 Mbit/s; no counters = not idle');
list($sl, $since) = scg_ar_cap_sleep(false, null, 10.0, array('down' => array(1, 500), 'up' => array(1, 500)));
list($sl2, $since2) = scg_ar_cap_sleep($sl, $since, 39.0, array('down' => array(1, 500), 'up' => array(1, 500)));
list($sl3, $since3) = scg_ar_cap_sleep($sl2, $since2, 40.0, array('down' => array(1, 500), 'up' => array(1, 500)));
list($sl4, $since4) = scg_ar_cap_sleep($sl3, $since3, 41.0, array('down' => array(300, 500), 'up' => array(1, 500)));
check(!$sl && !$sl2 && $sl3 && !$sl4 && $since4 === null, 'sleep after 30 s idle, wake immediately');
$ar->setGateway('GW_LTE', $pr['GW_LTE'], $gws['GW_LTE'], 1000.0);
for ($t = 1001; $t <= 1032; $t++) {
	$ar->tick((float)$t, $pipes, array('down' => 1000, 'up' => 1000));
}
check($ar->sleeping, 'service object: idle LTE line, pings sleep');
$ar->tick(1033.0, $pipes, array('down' => 1000 + 125000, 'up' => 1000));
check(!$ar->sleeping, 'traffic (1 Mbit/s) at the interface counters: pings resume');
$ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 1100.0);
for ($t = 1101; $t <= 1140; $t++) {
	$ar->tick((float)$t, $pipes, array('down' => 0, 'up' => 0));
}
check(!$ar->sleeping && !$ar->gwcap, 'without data cap the pings never sleep');

/* Reflector selection per gateway */
$p1 = scg_ts_sel_path('GW_WAN');
$p2 = scg_ts_sel_path('GW LTE/x');
check($p1 !== SCG_AR_TS_SEL && str_ends_with($p1, '/scg_ts_reflectors_GW_WAN.json') && str_ends_with($p2, '/scg_ts_reflectors_GW_LTE_x.json')
	&& scg_ts_sel_path(null) === SCG_AR_TS_SEL, 'selection file per gateway, name sanitized');
/* Issue #22: selection per gateway, bound to its address, independent of the default route */
$GLOBALS['FAKE_IFADDR'] = array('igb0' => '192.0.2.10', 'igb1.20' => '198.51.100.10');
$gw = null;
check(scg_ts_select_skip($cfg, 'igb0', $gw, $s, $bind) === null && $gw === 'GW_WAN' && $bind === '192.0.2.10',
	'no gateway given: the one of the default route, pings from its address');
$gw = null;
check(strpos((string)scg_ts_select_skip($cfg, 'igb1.20', $gw, $s), 'data cap') !== false && $gw === 'GW_LTE', 'no selection on a gateway with data cap');
$gw = 'GW_WAN';
check(scg_ts_select_skip($cfg, 'igb1.30', $gw, $s, $bind) === null && $gw === 'GW_WAN' && $bind === '192.0.2.10',
	'gateway given: selection even while the default route uses another interface');
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'down';
$gw = 'GW_WAN';
check(strpos((string)scg_ts_select_skip($cfg, 'igb0', $gw, $s, $bind), 'is down') !== false && $bind === null, 'no selection while the gateway is down');
$GLOBALS['FAKE_GWSTATUS']['GW_WAN'] = 'online';
unset($GLOBALS['FAKE_IFADDR']['igb0']);
$gw = 'GW_WAN';
check(strpos((string)scg_ts_select_skip($cfg, 'igb0', $gw, $s, $bind), 'no IPv4 address') !== false, 'no selection without an address on the interface');
$gw = 'GW_NONE';
check(strpos((string)scg_ts_select_skip($cfg, 'igb0', $gw, $s), 'does not exist') !== false, 'unknown gateway rejected');
unset($GLOBALS['FAKE_IFADDR']);
$single = $s;
$single['mode'] = 'single';
$gw = 'x';
check(scg_ts_select_skip($cfg, 'igb0', $gw, $single) === null && $gw === null, 'single mode: common selection file');
@unlink($p1);
file_put_contents($p1, json_encode(array('t' => 1, 'chosen' => array(array('ip' => '203.0.113.5', 'rtt' => 9, 'descr' => '', 'city' => '')), 'spare' => array())));
scg_ts_selection_store(array('203.0.113.6'), array(), array('203.0.113.5'), 'GW_WAN');
$sel = scg_ts_selection('GW_WAN');
check($sel['chosen'][0]['ip'] === '203.0.113.6' && isset($sel['exclude']['203.0.113.5']), 'replacements stored in the gateway file');
@unlink($p1);

unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
