<?php
/* Issue #54: queues that get a new number are reported (states keep old numbers) */
require __DIR__ . '/_boot.php';

$pipes = array(
	array('name' => 'A', 'queue' => array(array('name' => 'a1'), array('name' => 'a2'))),
	array('name' => 'B', 'queue' => array(array('name' => 'b1'))),
	array('name' => 'C'),
);
$seq = scg_dn_seq_numbers($pipes);
check($seq === array('a1' => 1, 'a2' => 2, 'b1' => 3), 'numbers follow the order in the config');
$pipes[0]['queue'][] = array('name' => 'a3');
$r = scg_dn_renumbered($seq, scg_dn_seq_numbers($pipes));
check(array_keys($r) === array('b1') && $r['b1'] === array(3, 4), 'a new queue in the first limiter shifts the following ones');
check(scg_dn_renumbered($seq, $seq) === array(), 'unchanged config: nothing renumbered');

/* apply: adding an interface renumbers queues of the other limiter */
$s = scg_default_settings('simple');
$s['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'prio' => 'high', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'));
ob_start();
$e = array(); $m = array();
unset($GLOBALS['scg_state_reset_hint']);
scg_apply($s, $e, $m);
$first = empty($GLOBALS['scg_state_reset_hint']);
$s['vlans'][] = array('if' => 'opt1', 'enable' => true, 'tag' => 'IOT', 'prio' => 'low', 'factor' => 0.2, 'down' => 'LimDown', 'up' => 'LimUp');
$e = array(); $m = array();
unset($GLOBALS['scg_state_reset_hint']);
scg_apply($s, $e, $m);
$second = !empty($GLOBALS['scg_state_reset_hint']);
$e2 = $e; $m2 = $m;
$e = array(); $m = array();
unset($GLOBALS['scg_state_reset_hint']);
scg_apply($s, $e, $m);
$third = empty($GLOBALS['scg_state_reset_hint']);
ob_end_clean();
check(!$e2, 'apply with new interface: ' . implode(' | ', $e2));
check($second, 'adding an interface asks for a state reset: ' . implode(' | ', $m2));
check($third, 'applying again unchanged asks for nothing');
