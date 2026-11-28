<?php
/* Reflector selection is skipped while the default route uses another WAN */
require __DIR__ . '/_boot.php';
putenv('FAKE_ROUTEIF=igb9');
@unlink(SCG_AR_TS_LOCK);
file_put_contents(SCG_AR_TS_SEL, json_encode(array('t' => 123, 'country' => 'AA', 'src' => 'country', 'tested' => 100, 'answered' => 90,
	'chosen' => array(array('ip' => '203.0.113.1', 'rtt' => 10, 'descr' => '', 'city' => '')), 'spare' => array(), 'err' => '')));
$r = scg_ts_select();
check(strpos($r['err'], 'selection skipped') !== false && $r['chosen'][0]['ip'] === '203.0.113.1' && $r['t'] == 123,
	'failover: selection skipped, old selection kept: ' . $r['err']);
check(!file_exists(SCG_AR_TS_LOCK), 'lock released');
putenv('FAKE_ROUTEIF');
