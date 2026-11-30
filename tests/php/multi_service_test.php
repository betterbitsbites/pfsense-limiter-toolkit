<?php
/* Issue #22 part E: one Autorate process per gateway (controllers, files, state, pinger, memory, main status) */
require __DIR__ . '/_boot.php';
global $config;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_LTE', 'interface' => 'opt2', 'ipprotocol' => 'inet'),
		array('name' => 'GW_WAN2', 'interface' => 'opt3', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_WAN2' => 'online', 'GW_VPN' => 'online');
/* Autorate maximum = limiter bandwidth: backup limiters 100/10 Mbit/s */
$__bk = array($config['dnshaper']['queue'][0]['bandwidth'] ?? null, $config['dnshaper']['queue'][1]['bandwidth'] ?? null);
$config['dnshaper']['queue'][0]['bandwidth']['item'][0] = array('bw' => '100', 'bwscale' => 'Mb');
$config['dnshaper']['queue'][1]['bandwidth']['item'][0] = array('bw' => '10', 'bwscale' => 'Mb');
$s = scg_load_settings();
$s['mode'] = 'gateway';
/* GW_WAN and GW_WAN2 share one pair; GW_LTE has its own; GW_VPN follows the group */
$s['gw'] = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
	'GW_WAN2' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'));
$a = scg_ar_settings();
$a['enable'] = true;
$a['monitor'] = true;
$a['down']['pipe'] = '';
$a['up']['pipe'] = '';
$vals = array('enable' => true, 'down' => array('min' => '10', 'base' => '80', 'max' => '100'), 'up' => array('min' => '1', 'base' => '8', 'max' => '10'));
$a['gw'] = array('GW_WAN' => $vals, 'GW_LTE' => $vals, 'GW_WAN2' => $vals);

/* Controllers: one per pair, first enabled gateway of a shared pair, 'gws' = all gateways of the pair */
$c = scg_ar_gw_controllers($a, $s);
check(array_keys($c) === array('GW_WAN', 'GW_LTE') && $c['GW_WAN']['gws'] === array('GW_WAN', 'GW_WAN2') && $c['GW_LTE']['gws'] === array('GW_LTE'),
	'controllers: one per pair, shared pair lists both gateways');
$b = $a;
$b['gw']['GW_WAN']['enable'] = false;
$c2 = scg_ar_gw_controllers($b, $s);
check(isset($c2['GW_WAN2']) && !isset($c2['GW_WAN']) && $c2['GW_WAN2']['pair'] == 1, 'shared pair: next enabled gateway controls');
$b['gw']['GW_LTE']['down'] = array('min' => '', 'base' => '', 'max' => '');
$b['gw']['GW_LTE']['up'] = array('min' => '', 'base' => '', 'max' => '');
check(!isset(scg_ar_gw_controllers($b, $s)['GW_LTE']), 'profile without values: no controller');

/* Children: controllers; without any, a measuring process for the default-route gateway (monitor) */
$ch = scg_ar_gw_children($a, $s, 'GW_WAN');
check(array_keys($ch) === array('GW_WAN', 'GW_LTE') && $ch['GW_WAN']['prof']['pipes']['down'] === 'LimDown', 'children = controllers in pair order');
$off = $a;
foreach ($off['gw'] as $k => $v) {
	$off['gw'][$k]['enable'] = false;
}
$ch = scg_ar_gw_children($off, $s, 'GW_WAN2');
check(array_keys($ch) === array('GW_WAN2') && $ch['GW_WAN2']['gws'] === array('GW_WAN', 'GW_WAN2') && empty($ch['GW_WAN2']['prof']['enable']),
	'no controller: one measuring process for the default-route gateway');
$off['monitor'] = false;
check(scg_ar_gw_children($off, $s, 'GW_WAN') === array(), 'no controller and no latency monitor: no process');
$e = scg_ar_gw_child_entry($a, $s, 'GW_VPN');
check($e['prof'] === null && $e['gws'] === array('GW_VPN'), 'entry of a gateway without own pair');

/* Primary: process whose pair holds the gateway of the default route */
$ch = scg_ar_gw_children($a, $s, null);
check(scg_ar_gw_primary($ch, $s, 'igb0') === 'GW_WAN' && scg_ar_gw_primary($ch, $s, 'igb1.20') === 'GW_LTE', 'primary from the default route interface');
check(scg_ar_gw_primary($ch, $s, 'igb1.30') === 'GW_WAN', 'default route via the second gateway of a shared pair: that pair is primary');
check(scg_ar_gw_primary($ch, $s, 'ovpnc1') === 'GW_WAN', 'VPN as default route: active member of the followed group');
check(scg_ar_gw_primary($ch, $s, 'ovpnc1', array('GW_WAN' => 'down', 'GW_LTE' => 'online')) === 'GW_LTE', 'followed group failed over');
check(scg_ar_gw_primary(array('GW_LTE' => $ch['GW_LTE']), $s, 'igb0') === null, 'default-route gateway without process: no primary');

/* Files per gateway */
check(scg_ar_gw_path(SCG_AR_STATUS, null) === SCG_AR_STATUS && str_ends_with(scg_ar_gw_path(SCG_AR_STATUS, 'GW_LTE'), '/scg_autorate_GW_LTE.json')
	&& str_ends_with(scg_ar_gw_path(SCG_AR_LONG, 'GW x/1'), '/scg_autorate_history_GW_x_1.jsonl')
	&& str_ends_with(scg_ar_gw_path(SCG_AR_BASELINE, 'GW_WAN'), '/scg_autorate_baseline_GW_WAN.json'), 'path helper: name before the extension, sanitized');
foreach (scg_ar_gw_status_files() as $f) {
	@unlink($f);
}
@file_put_contents(scg_ar_gw_path(SCG_AR_STATUS, 'GW_WAN'), '{}');
@file_put_contents(scg_ar_gw_path(SCG_AR_STATUS, 'GW_LTE'), '{}');
$sf = scg_ar_gw_status_files();
check(count($sf) == 2 && !in_array(SCG_AR_STATUS, $sf, true), 'status files of the gateway processes found (not the main file)');

/* State decision */
check(scg_ar_gw_state(true, '192.0.2.10', true, false, false) === 'paused', 'speed test: paused');
check(scg_ar_gw_state(false, '192.0.2.10', true, false, false) === 'control', 'online with traffic: control');
check(scg_ar_gw_state(false, '192.0.2.10', false, false, false) === 'control', 'marked down but carries traffic: control');
check(scg_ar_gw_state(false, '192.0.2.10', true, true, false) === 'idle', 'online without traffic: idle');
check(scg_ar_gw_state(false, '192.0.2.10', true, true, true) === 'sleeping', 'data cap and idle: sleeping');
check(scg_ar_gw_state(false, '192.0.2.10', false, true, false) === 'down' && scg_ar_gw_state(false, '192.0.2.10', false, true, true) === 'down',
	'down and without traffic: down');
check(scg_ar_gw_state(false, null, true, false, false) === 'down', 'no address: down');
check(scg_ar_gw_online(array('GW_WAN', 'GW_WAN2'), array('GW_WAN' => 'down', 'GW_WAN2' => 'online')) &&
	!scg_ar_gw_online(array('GW_WAN'), array('GW_WAN' => 'down')) && scg_ar_gw_online(array('GW_X'), array()), 'online: any gateway of the pair not down (unknown = online)');

/* Interface address */
check(scg_ar_ifconfig_ipv4(array('igb0: flags=8843<UP> mtu 1500', "\tinet6 fe80::1%igb0 prefixlen 64", "\tinet 169.254.1.1 netmask 0xffff0000",
	"\tinet 192.0.2.10 netmask 0xffffff00 broadcast 192.0.2.255")) === '192.0.2.10', 'ifconfig: first usable IPv4 address');
check(scg_ar_ifconfig_ipv4(array("\tinet 198.51.100.7 --> 198.51.100.1 netmask 0xffffffff")) === '198.51.100.7', 'ifconfig: point-to-point address');
check(scg_ar_ifconfig_ipv4(array("\tinet6 fe80::1%igb0 prefixlen 64")) === null, 'ifconfig: no IPv4');
$GLOBALS['FAKE_IFADDR'] = array('igb0' => '192.0.2.10');
check(scg_ar_if_ipv4('igb0') === '192.0.2.10' && scg_ar_if_ipv4('igb9') === null && scg_ar_if_ipv4('') === null, 'interface address via find_interface_ip');
putenv("FAKE_IFCONFIG=\tinet 203.0.113.9 netmask 0xffffff00");
check(scg_ar_if_ipv4('igb9') === '203.0.113.9', 'fallback: ifconfig');
putenv('FAKE_IFCONFIG');
unset($GLOBALS['FAKE_IFADDR']);

/* Pinger: ICMP ID base aligned to 64, replies filtered by destination */
check(scg_ar_icmp_base(1) === 64 && scg_ar_icmp_base(1023) === 65472 && scg_ar_icmp_base(1024) === 0 && scg_ar_icmp_base(5) % 64 === 0,
	'ID base = pid * 64 (mod 65536)');
$ids = array();
foreach (array(4000, 4001, 4002, 4003) as $pid) {
	for ($k = 0; $k < 64; $k++) {
		$ids[(scg_ar_icmp_base($pid) + $k) & 0xffff] = true;
	}
}
check(count($ids) == 256, 'processes with neighbouring PIDs never share an ICMP ID');
$pkt = function ($src, $dst) {
	$ip = pack('CCnnnCCn', 0x45, 0, 28, 1, 0, 64, 1, 0) . inet_pton($src) . inet_pton($dst);
	return $ip . pack('CCnnn', 0, 0, 0, 4096, 1);
};
$r = $pkt('192.0.2.200', '198.51.100.10');
check(scg_ar_ip_dst($r) === '198.51.100.10' && scg_ar_ip_dst('short') === null, 'destination address from the IP header');
check(scg_ar_reply_for($r, null) && scg_ar_reply_for($r, '198.51.100.10') && !scg_ar_reply_for($r, '192.0.2.10'),
	'unbound socket takes all replies, bound socket only those to its address');

/* Memory migration from the shared file */
$shared = array('refl' => array('192.0.2.1' => 9.0), 'learned' => array('down' => array('pipe' => 'LimDown', 'kbit' => 1)),
	'learned_gw' => array('GW_WAN' => array('down' => 70000, 'up' => 7000), 'GW_LTE' => array('down' => 5000)),
	'refl_line' => array('gw:GW_WAN' => array('refl' => array('192.0.2.1' => 11.5), 'tsup' => array()), 'gw:GW_LTE' => array('refl' => array('192.0.2.1' => 40.0))));
$m = scg_ar_gw_mem_migrate($shared, 'GW_WAN');
check($m['learned_gw'] === array('GW_WAN' => array('down' => 70000, 'up' => 7000)) && array_keys($m['refl_line']) === array('gw:GW_WAN')
	&& $m['refl'] === array() && !isset($m['learned']), 'migration: only learned base and line latencies of this gateway');
$m2 = scg_ar_gw_mem_migrate(array('learned_gw' => array('GW_WAN' => array('down' => 1))), 'GW_WAN');
check($m2['learned_gw'] === array() && $m2['refl_line'] === array(), 'old file without line latencies: no learned base taken');
check(scg_ar_gw_mem_migrate(null, 'GW_WAN')['learned_gw'] === array(), 'no shared file: empty memory');
@unlink(scg_ar_gw_path(SCG_AR_BASELINE, 'GW_WAN'));
file_put_contents(SCG_AR_BASELINE, json_encode($shared));
$m = scg_ar_mem_load('GW_WAN');
check(($m['learned_gw']['GW_WAN']['down'] ?? null) == 70000, 'no own memory file: taken from the shared file');
file_put_contents(scg_ar_gw_path(SCG_AR_BASELINE, 'GW_WAN'), json_encode(array('learned_gw' => array('GW_WAN' => array('down' => 55000)), 'refl_line' => array())));
check(scg_ar_mem_load('GW_WAN')['learned_gw']['GW_WAN']['down'] == 55000, 'own memory file wins');
check(scg_ar_mem_load()['learned']['down']['kbit'] == 1, 'single mode: shared file');
@unlink(scg_ar_gw_path(SCG_AR_BASELINE, 'GW_WAN'));
@unlink(SCG_AR_BASELINE);

/* A gateway process: own pair, migrated learned base and line latency, down = limits at base */
$cfg = $a;
$cfg['reflectors'] = '192.0.2.1';
$cfg['learnbase'] = true;
$ar = new SCGAutorate($cfg, scg_ar_gw_mem_migrate($shared, 'GW_WAN'), true);
$ar->resolve(array(1 => array('name' => 'Backup_Down'), 2 => array('name' => 'Backup_Up'), 3 => array('name' => 'LimDown'), 4 => array('name' => 'LimUp')));
$e = scg_ar_gw_child_entry($cfg, $s, 'GW_WAN');
$ar->setGateway('GW_WAN', $e['prof'], scg_gateways()['GW_WAN'], 100.0);
$ar->gwList = $e['gws'];
check($ar->dirs['down']['shaper'] == 70000 && $ar->dirs['down']['num'] == 3 && $ar->refl['192.0.2.1']['baseline'] == 11.5,
	'process starts with the migrated learned base and base latency of its line');
$pipes = array(3 => array('bw' => 70000000, 'bytes' => 0), 4 => array('bw' => 7000000, 'bytes' => 0));
$ar->tick(101.0, $pipes, array('down' => 0, 'up' => 0));
$ar->dirs['down']['shaper'] = 30000;
$ar->dirs['down']['applied'] = 30000;
$ar->holdBase = true;
$ap = $ar->tick(102.0, $pipes, array('down' => 0, 'up' => 0));
check(($ap[3] ?? null) == 70000 && $ar->dirs['down']['state'] === 'gw_down' && scg_ar_state_text('gw_down') !== 'gw_down', 'down: limit back to the (learned) base');
$ar->holdBase = false;
check($ar->lineIdle(), 'no traffic on the interfaces: line idle');
$ar->tick(103.0, $pipes, array('down' => 10000000, 'up' => 0));
check(!$ar->lineIdle(), 'traffic: line not idle');
$ar->gwstate = 'control';
$ar->gwonline = true;
$ar->bindAddr = '192.0.2.10';
$ar->primary = true;
$st = $ar->status('socket');
check($st['gw'] === 'GW_WAN' && $st['gwactive'] === 'GW_WAN' && $st['gws'] === array('GW_WAN', 'GW_WAN2') && $st['gwpair'] == 1
	&& $st['gwstate'] === 'control' && $st['gwonline'] === true && $st['bind'] === '192.0.2.10' && $st['primary'] === true,
	'process status: gw, gws, gwpair, gwstate, gwonline, bind, primary');
$mem = $ar->memory();
check(isset($mem['refl_line']['gw:GW_WAN']) && isset($mem['learned_gw']['GW_WAN']), 'process memory keeps its gateway values');

/* Main status of the parent: copy of the primary's status, gws/primary overwritten, multi */
$sw = $st;
$sl = $st;
$sl['gw'] = 'GW_LTE';
$sl['gwstate'] = 'sleeping';
$sl['primary'] = false;
$main = scg_ar_multi_status(array('GW_WAN' => $sw, 'GW_LTE' => $sl, 'GW_X' => null), 'GW_WAN', 4242);
check($main['multi'] === true && $main['primary'] === 'GW_WAN' && $main['gw'] === 'GW_WAN' && array_keys($main['gws']) === array('GW_WAN', 'GW_LTE')
	&& $main['gws']['GW_LTE']['gwstate'] === 'sleeping' && $main['gws']['GW_WAN']['gws'] === array('GW_WAN', 'GW_WAN2') && $main['pid'] === 4242
	&& $main['gwmode'] === true && isset($main['dirs']['down']), 'main status: top level = primary, gws = full status per gateway in order, no stale entries');
$main = scg_ar_multi_status(array('GW_WAN' => null, 'GW_LTE' => $sl), 'GW_WAN');
check($main['primary'] === null && $main['gw'] === 'GW_LTE' && array_keys($main['gws']) === array('GW_LTE'), 'primary without status: first available, primary null');
$main = scg_ar_multi_status(array(), null);
check($main['multi'] === true && $main['gws'] === array() && $main['primary'] === null && isset($main['dirs']), 'no process status: minimal main status');
$j = json_decode(json_encode(scg_ar_multi_status(array('GW_WAN' => $sw), 'GW_WAN')), true);
check(is_array($j['gws']['GW_WAN']['gws']) && $j['primary'] === 'GW_WAN', 'main status survives JSON');

/* Status read per gateway */
file_put_contents(scg_ar_gw_path(SCG_AR_STATUS, 'GW_WAN'), json_encode($sw));
check((scg_ar_status('GW_WAN')['gwstate'] ?? null) === 'control', 'scg_ar_status(<gw>) reads the file of that process');
foreach (scg_ar_gw_status_files() as $f) {
	@unlink($f);
}
check(scg_ar_pid_alive(getmypid()) && !scg_ar_pid_alive(0), 'pid check');

unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
foreach (array(0, 1) as $__i) {
	if ($__bk[$__i] === null) {
		unset($config['dnshaper']['queue'][$__i]['bandwidth']);
	} else {
		$config['dnshaper']['queue'][$__i]['bandwidth'] = $__bk[$__i];
	}
}
