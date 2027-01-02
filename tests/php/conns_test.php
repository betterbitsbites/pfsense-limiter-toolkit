<?php
/* Connections that may bypass the limiters: pfctl parsing, groups, kill, reset per interface */
require __DIR__ . '/_boot.php';
$log = dirname(SCG_CONNS_SNAP) . '/pfctl.log';
@unlink($log);
@unlink(SCG_CONNS_SNAP);
file_put_contents(SCG_APPLIED, (string)(time() - 3600));
$lines = array();
exec(SCG_PFCTL . ' -vvss', $lines);
$st = scg_states_parse($lines);
check(count($st) == 14 && $st[0]['dir'] === 'in' && $st[1]['lnat'] === '10.0.1.5:40000' && $st[1]['id'] === 'bbbb000000000002/0000abcd', 'pfctl -vvss parsed (' . count($st) . ' states)');
check($st[0]['age'] == 18000 && $st[0]['bytes'] == 2001000 && $st[0]['rule'] === 'Default allow LAN', 'age, bytes and rule description');
$r = scg_conn_list();
$g = array();
foreach ($r['list'] as $c) {
	$g[$c['grp']][] = $c;
}
check(count($g['old'] ?? array()) == 1 && $g['old'][0]['client'] === '10.0.1.5:40000' && $g['old'][0]['ids'] === 'aaaa000000000001/0000abcd,bbbb000000000002/0000abcd',
	'old LAN connection listed with its NAT state; new one not listed');
$pf = array();
foreach ($g['portfwd'] ?? array() as $c) {
	$pf[$c['client']] = $c;
}
check(count($pf) == 4 && isset($pf['10.0.3.20:27015']) && $pf['10.0.3.20:27015']['ids'] === 'cccc000000000004/0000abcd,dddd000000000005/0000abcd' && !$pf['10.0.3.20:27015']['rdrpass'],
	'port forward listed with the inside state');
check(isset($pf['10.0.3.21:8080']) && $pf['10.0.3.21:8080']['if'] === 'igb0' && $pf['10.0.3.21:8080']['rdrpass'] &&
	$pf['10.0.3.21:8080']['ids'] === '1111000000000010/0000abcd,1111000000000011/0000abcd',
	'port forward state on "all" mapped to the WAN by its address, rdr pass flagged');
check(!$pf['10.0.3.21:8080']['upnp'] && !$pf['10.0.3.20:27015']['upnp'], 'normal port forwards are not UPnP');
check($pf['10.0.3.22:13630']['upnp'] && $pf['10.0.3.22:13630']['rdrpass'] && $pf['10.0.3.22:13630']['ids'] === '2222000000000012/0000abcd,2222000000000013/0000abcd',
	'PCP mapping recognized (label of the miniupnpd anchor), with its inside state');
check($pf['10.0.3.23:5000']['upnp'], 'UPnP IGD mapping with a program-chosen label recognized by the anchor listing');
check(scg_state_is_upnp(array('rdrpass' => true, 'rdrlabel' => 'NAT-PMP 5000 udp'), array()) && !scg_state_is_upnp(array('rdrpass' => true, 'rdrlabel' => 'x'), array()),
	'without the anchor listing: PCP/NAT-PMP labels still recognized');
check(count($g['self'] ?? array()) == 1 && $g['self'][0]['remote'] === '192.0.2.99:1194', 'pfSense itself listed, its own pings (ICMP) not');
check($r['list'][0]['rate'] === null, 'first query: no rate yet');
$r2 = scg_conn_list(null, microtime(true) + 2);
check($r2['list'][0]['rate'] === 0.0 || $r2['list'][0]['rate'] === 0, 'second query: rate from the byte difference');
check(scg_conn_kill('aaaa000000000001/0000abcd,bad id;rm -rf /,bbbb000000000002/0000abcd') == 2, 'kill only well-formed state IDs');
$l = (string)@file_get_contents($log);
check(strpos($l, '-k id -k aaaa000000000001/0000abcd') !== false && strpos($l, 'rm -rf') === false, 'pfctl called with the state ID');
@unlink($log);
check(scg_if_reset_states('lan') === 3, 'reset LAN: 2 LAN states + 1 NAT state at the WAN');
$l = (string)@file_get_contents($log);
check(strpos($l, '-i igb1 -Fs') !== false && strpos($l, 'bbbb000000000002/0000abcd') !== false, 'interface states flushed, NAT state killed');
check(scg_if_reset_states('wan') === null && scg_if_reset_states('nope') === null, 'WAN and unknown interfaces are refused');
@unlink($log);
check(scg_if_reset_states('opt5') === 2, 'reset VPN tunnel: 1 tunnel state + 1 inside state');
$l = (string)@file_get_contents($log);
check(strpos($l, '-i ovpnc1 -Fs') !== false && strpos($l, 'ffff000000000007/0000abcd') !== false && strpos($l, '-i igb0') === false &&
	strpos($l, 'eeee000000000006') === false, 'tunnel states flushed, inside state killed, WAN and tunnel transport untouched');

/* gateway per interface (policy routing) from route-to in the states */
@unlink(SCG_CONNS_SNAP);
$mk = function ($b1, $b2) {
	return array(
		'igb1 tcp 192.0.2.10:443 <- 10.0.1.5:40000       ESTABLISHED:ESTABLISHED',
		"   age 00:10:00, expires in 23:59:59, 10:20 pkts, 1000:{$b1} bytes, anchor 0, rule 300",
		'   id: aaaa000000000001 creatorid: 0000abcd route-to: 198.51.100.1@ovpnc1',
		'igb1 tcp 192.0.2.11:443 <- 10.0.1.6:40001       ESTABLISHED:ESTABLISHED',
		"   age 00:10:00, expires in 23:59:59, 10:20 pkts, 1000:{$b2} bytes, anchor 0, rule 300",
		'   id: aaaa000000000002 creatorid: 0000abcd route-to: 203.0.113.1@igb0',
	);
};
$t0 = microtime(true);
scg_conn_list($mk(0, 0), $t0);
$r = scg_conn_list($mk(3000000, 1000000), $t0 + 1);
$rt = (array)$r['routes'];
check(isset($rt['igb1']) && $rt['igb1'][0][0] === 'ovpnc1' && $rt['igb1'][0][1] === 'VPN_PROVIDER' && $rt['igb1'][0][2] == 24000000 && $rt['igb1'][1][0] === 'igb0',
	'LAN traffic split by gateway: ' . json_encode($rt['igb1'] ?? null));

/* Issue #18: "not shaped" breakdown from directional state rates */
scg_cfg_set('openvpn/openvpn-client', array(array('vpnid' => 1, 'protocol' => 'UDP4', 'server_port' => '1194')));
@unlink(SCG_CONNS_SNAP);
file_put_contents(SCG_APPLIED, (string)(time() - 600));
$mk = function ($k) {
	return array(
		/* LAN client, NAT at the WAN, older than the apply (age 20 min) */
		'igb1 tcp 192.0.2.10:443 <- 10.0.1.5:40000       ESTABLISHED:ESTABLISHED',
		'   age 00:20:00, expires in 23:59:59, 10:20 pkts, ' . (1000 * $k) . ':' . (8000 * $k) . ' bytes, anchor 0, rule 300',
		'   id: 0a00000000000001 creatorid: 0000abcd',
		'igb0 tcp 203.0.113.2:12345 (10.0.1.5:40000) -> 192.0.2.10:443       ESTABLISHED:ESTABLISHED',
		'   age 00:20:00, expires in 23:59:59, 10:20 pkts, ' . (1000 * $k) . ':' . (8000 * $k) . ' bytes, anchor 0, rule 4',
		'   id: 0a00000000000002 creatorid: 0000abcd',
		/* LAN client to another local network: no WAN/VPN state, not internet */
		'igb1 tcp 10.0.3.20:22 <- 10.0.1.5:40001       ESTABLISHED:ESTABLISHED',
		'   age 00:20:00, expires in 23:59:59, 10:20 pkts, ' . (500 * $k) . ':' . (500 * $k) . ' bytes, anchor 0, rule 300',
		'   id: 0a00000000000003 creatorid: 0000abcd',
		/* pfSense itself: VPN tunnel transport (udp 1194) and a download */
		'igb0 udp 203.0.113.2:50000 -> 192.0.2.99:1194       MULTIPLE:MULTIPLE',
		'   age 01:00:00, expires in 00:00:59, 10:20 pkts, ' . (300 * $k) . ':' . (2000 * $k) . ' bytes, anchor 0, rule 5',
		'   id: 0a00000000000004 creatorid: 0000abcd',
		'igb0 tcp 203.0.113.2:50001 -> 198.51.100.7:443       ESTABLISHED:ESTABLISHED',
		'   age 00:00:30, expires in 23:59:59, 10:20 pkts, ' . (10 * $k) . ':' . (100 * $k) . ' bytes, anchor 0, rule 5',
		'   id: 0a00000000000005 creatorid: 0000abcd',
	);
};
$t0 = microtime(true);
$r = scg_conn_list($mk(0), $t0);
check(empty($r['sums']['ok']), 'breakdown: no rates on the first query');
$r = scg_conn_list($mk(1000), $t0 + 1);
$sm = $r['sums'];
$inet = (array)$sm['inet'];
check(isset($inet['igb1']) && $inet['igb1'][0] == 64000000 && $inet['igb1'][1] == 8000000, 'internet traffic of LAN by direction, local traffic left out: ' . json_encode($inet));
check(((array)$sm['old'])['igb1'][0] == 64000000, 'old connection counted');
check(isset(scg_vpn_transport_ports()['udp|1194']) && $sm['selfvpn'] == array(16000000, 2400000) && $sm['self'] == array(16800000, 2480000), 'pfSense itself and VPN transport: ' . json_encode(array($sm['self'], $sm['selfvpn'])));
$b = scg_unshaped_breakdown($sm, array('wan' => array(100e6, 20e6), 'lim' => array(30e6, 10e6), 'vpn' => array(14e6, 2e6),
	'queues' => array('LAN' => array(4e6, 8e6))), array('igb1' => 'LAN'));
$by = (array)$b['bypass'];
check($b['total'] == array(70e6, 10e6) && $by['igb1']['down'] == 60e6 && $by['igb1']['up'] == 0, 'bypass of LAN = internet traffic minus its queues');
check($b['vpnover'] == array(2e6, 4e5) && $b['self'] == array(8e5, 8e4) && abs($b['other'][0] - (70e6 - 60e6 - 2e6 - 8e5)) < 1, 'VPN overhead, pfSense itself, rest: ' . json_encode($b));
$c1 = scg_unshaped_counters(array('LimDown' => true), array('LimUp' => true),
	array('pipes' => array(array('name' => 'LimDown', 'bytes' => 1000, 'queues' => array(array('name' => 'D1_LAN_qDefault', 'bytes' => 400), array('name' => 'D_LAN_qBulk', 'bytes' => 100))),
		array('name' => 'LimUp', 'bytes' => 50, 'queues' => array(array('name' => 'U1_LAN_qDefault', 'bytes' => 20))))),
	array(array('kind' => 'wan', 'in' => 2000, 'out' => 100), array('kind' => 'lan', 'in' => 5, 'out' => 5), array('kind' => 'vpn', 'in' => 300, 'out' => 30)));
check($c1['wan'] == array(2000, 100) && $c1['lim'] == array(1000, 50) && $c1['queues']['LAN'] == array(500, 20) && $c1['vpn'] == array(300, 30), 'counters for the breakdown');
