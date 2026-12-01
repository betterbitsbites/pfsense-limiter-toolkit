<?php
/* Latency per interface per gateway (issue #24): active interfaces from the gateway's queues, channels per gateway */
require __DIR__ . '/_boot.php';
$q = function ($b1, $b2, $b3) {
	return array(
		'q00001  50 sl. 0 flows (1 buckets) sched 1 weight 4 lmax 0 pri 0',
		'  0 ip           0.0.0.0/0             0.0.0.0/0     10     ' . $b1 . '  0    0   0',
		'q00002  50 sl. 0 flows (1 buckets) sched 3 weight 4 lmax 0 pri 0',
		'  0 ip           0.0.0.0/0             0.0.0.0/0     10     ' . $b2 . '  0    0   0',
		'q00003  50 sl. 0 flows (1 buckets) sched 3 weight 8 lmax 0 pri 0',
		'  0 ip           0.0.0.0/0             0.0.0.0/0     10     ' . $b3 . '  0    0   0',
	);
};
$qname = array(
	1 => array('name' => 'D1_IKIDS_qBulk', 'pipe' => 1),
	2 => array('name' => 'D2_IKIDS_qBulk', 'pipe' => 3),
	3 => array('name' => 'U2_ILAN_qDefault', 'pipe' => 4),
);
$b = scg_ar_queue_tag_bytes($q(900000, 1000, 2000), $qname, array(3, 4));
check($b === array('IKIDS' => 1000.0, 'ILAN' => 2000.0) || $b == array('IKIDS' => 1000, 'ILAN' => 2000), 'bytes per tag only from the queues of this gateway\'s limiters');

$act = array();
$last = null;
check(scg_ar_lat_activity($act, $last, array('IKIDS' => 1000, 'ILAN' => 2000), 100) === false && !$act, 'first query: nothing active yet');
/* 10 s later: IKIDS +500 KB (50 KB/s), ILAN +5 KB (probes only) */
check(scg_ar_lat_activity($act, $last, array('IKIDS' => 501000, 'ILAN' => 7000), 110) === true && array_keys($act) === array('IKIDS'), 'interface with traffic becomes active, probe traffic alone does not');
check(scg_ar_lat_activity($act, $last, array('IKIDS' => 502000, 'ILAN' => 8000), 120) === false && isset($act['IKIDS']), 'quiet for a moment: stays active');
check(scg_ar_lat_activity($act, $last, array('IKIDS' => 502000, 'ILAN' => 8000), 111 + SCG_AR_LAT_ACT_S) === true && !$act, 'quiet for 5 min: no longer active');

$all = array(
	array('tag' => 'IKIDS', 'if' => 'opt1', 'tos' => 12, 'class' => 'qDefault', 'gw' => 'GW_A', 'gws' => array('GW_A', 'GW_B')),
	array('tag' => 'ILAN', 'if' => 'lan', 'tos' => 28, 'class' => 'qDefault', 'gw' => 'GW_A', 'gws' => array('GW_A', 'GW_B')),
	array('tag' => 'IDMZ', 'if' => 'opt3', 'tos' => 44, 'class' => 'qDefault', 'gw' => 'GW_A', 'gws' => array('GW_A')),
);
$c = scg_ar_lat_channels_for($all, 'GW_B', true, array());
check(count($c) == 2 && $c[0]['gw'] === 'GW_B', 'default route: all interfaces with a probe rule on this gateway');
$c = scg_ar_lat_channels_for($all, 'GW_B', false, array('ILAN' => 1));
check(count($c) == 1 && $c[0]['tag'] === 'ILAN', 'no default route: only active interfaces');
check(scg_ar_lat_channels_for($all, null, false, array()) === $all, 'single mode: all channels unchanged');
