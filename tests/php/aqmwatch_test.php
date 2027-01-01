<?php
/* Issue #52: repair CoDel automatically when queues lost their AQM */
require __DIR__ . '/_boot.php';

$rf = sys_get_temp_dir() . '/scg_test_rules.limiter';
file_put_contents($rf, "pipe 1 config bw 100Mb\n");
$t = time();
touch($rf, $t - 100);
$calls = 0;
$res = array(5, 0);
$rec = function () use (&$calls, &$res) { $calls++; return $res; };

$st = array();
check(scg_aqm_watch($st, $t, 0, $rec, $rf) === null && $calls == 0, 'all queues with AQM: nothing to do');
check(scg_aqm_watch($st, $t + 10, 5, $rec, $rf) === null && $calls == 0, 'checks only every 30 s');
check(scg_aqm_watch($st, $t + 30, 5, $rec, $rf) === null && $calls == 0, 'first check without AQM: wait for a second one');
check(scg_aqm_watch($st, $t + 60, 5, $rec, $rf) === array(5, 0) && $calls == 1, 'second check without AQM: limiters re-created');
check(scg_aqm_watch($st, $t + 90, 5, $rec, $rf) === null && scg_aqm_watch($st, $t + 120, 5, $rec, $rf) === null && $calls == 1,
	'at most one repair per 10 minutes');
check(scg_aqm_watch($st, $t + 700, 5, $rec, $rf) === array(5, 0) && $calls == 2, 'after 10 minutes: repaired again');

/* rules file just rewritten (Generate or filter reload running): wait */
$st = array();
scg_aqm_watch($st, $t + 1000, 3, $rec, $rf);
touch($rf, $t + 1025);
check(scg_aqm_watch($st, $t + 1030, 3, $rec, $rf) === null && $calls == 2, 'limiter rules changed in the last 15 s: no repair yet');
check(scg_aqm_watch($st, $t + 1060, 3, $rec, $rf) === array(5, 0) && $calls == 3, 'rules unchanged again: repaired');
touch($rf, $t - 100);

/* repairs that leave queues without AQM: give up after 3, until all queues have AQM again */
$st = array();
$res = array(4, 4);
$now = $t;
$n = 0;
for ($i = 0; $i < 20; $i++) {
	$now += 700;
	if (scg_aqm_watch($st, $now, 4, $rec, $rf) !== null) {
		$n++;
	}
}
check($n == 3 && $st['gaveup'], 'gives up after 3 repairs that did not help');
scg_aqm_watch($st, $now + 700, 0, $rec, $rf);
check(!$st['gaveup'] && $st['fails'] == 0, 'all queues with AQM again: watching restarts');
@unlink($rf);

/* option on by default, also for saved settings without the key */
check(scg_ar_settings()['aqmfix'] === true, 'option on by default');
