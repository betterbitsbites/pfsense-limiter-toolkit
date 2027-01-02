<?php
/* Issue #19: connections started from the internet (port forwards) get queues */
require __DIR__ . '/_boot.php';
global $config;
$s = scg_load_settings();
check(!empty($s['inbound']), 'option on by default');
$p = scg_build_plan($s);
$ib = array_values(array_filter($p['rules'], function($r) { return ($r['direction'] ?? '') === 'in' && isset($r['destination']['network']); }));
$tags = array();
foreach ($s['vlans'] as $v) {
	if (!empty($v['enable'])) {
		$tags[$v['tag']] = $v['if'];
	}
}
$ok = count($ib) == count($tags);
foreach ($ib as $r) {
	$ok = $ok && preg_match('/^D_([A-Za-z0-9]+)_qDefault$/', $r['dnpipe'], $m) && $r['pdnpipe'] === "U_{$m[1]}_qDefault" &&
		$r['destination']['network'] === ($tags[$m[1]] ?? '') && $r['interface'] === implode(',', scg_wan_interfaces()) &&
		$r['type'] === 'match' && $r['floating'] === 'yes' && strpos($r['descr'], 'Inbound') !== false && strlen($r['descr']) <= SCG_DESCR_MAX;
}
check($ok, 'one rule per interface: in on the WAN interfaces, destination = interface network, In pipe D_, Out pipe U_ (' . count($ib) . ')');
$last = array_slice($p['rules'], -count($ib));
check($last === $ib || !empty($s['latprobe']), 'inbound rules after the interface rules');
$s2 = $s;
$s2['inbound'] = false;
$p2 = scg_build_plan($s2);
check(count($p2['rules']) == count($p['rules']) - count($ib), 'option off: no inbound rules');

/* connection list: a port forward to a shaped interface is shaped once the rule is applied */
@unlink(SCG_CONNS_SNAP);
$grp = function() {
	$g = array();
	foreach (scg_conn_list()['list'] as $c) {
		$g[$c['grp']][] = $c;
	}
	return $g;
};
file_put_contents(SCG_APPLIED, (string)(time() - 1000000));
check(count($grp()['portfwd'] ?? array()) == 4, 'inbound rule not applied: port forwards (incl. 2 UPnP mappings) listed');
$saved = $config['filter']['rule'] ?? null;
$config['filter']['rule'] = array_merge((array)($saved ?? array()), $ib);
check(scg_is_applied_inbound(), 'applied inbound rules found in the config');
$pf = $grp()['portfwd'] ?? array();
check(count($pf) == 3 && !array_filter($pf, function ($c) { return !$c['rdrpass']; }), 'inbound rule applied before the connection started: not listed, rdr pass and UPnP still listed');
file_put_contents(SCG_APPLIED, (string)time());
check(count($grp()['portfwd'] ?? array()) == 4, 'connection older than the rule: still listed (needs a state reset)');
if ($saved === null) { unset($config['filter']['rule']); } else { $config['filter']['rule'] = $saved; }
@unlink(SCG_CONNS_SNAP);
