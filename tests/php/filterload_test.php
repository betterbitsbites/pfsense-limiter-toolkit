<?php
/* Issue #50: report when pf rejects the generated ruleset (pfSense notice "filter_load") */
require __DIR__ . '/_boot.php';

$TEST_NOTICES = array();
function get_notices($category = 'all') { return $GLOBALS['TEST_NOTICES']; }

$st = sys_get_temp_dir() . '/scg_test_filter_reload_status';
$now = time();
$err = 'There were error(s) loading the rules: /tmp/rules.debug:403: rule expands to no valid combination - The line in question reads [403]: match in on { em1 } inet6 proto udp from 192.0.2.10 to $X';

check(scg_filter_load_error(array(), $st) === null, 'no notices: no error');
$n = array($now - 100 => array('id' => 'filter_load', 'notice' => $err, 'category' => 'Filter Reload'),
	$now - 50 => array('id' => 'something_else', 'notice' => 'other', 'category' => 'General'));
file_put_contents($st, "Initializing\nGenerating filter rules\nDone\n");
touch($st, $now - 200);
clearstatcache(true, $st); /* filemtime() is cached, touch() does not reset it on every PHP version */
$e = scg_filter_load_error($n, $st);
check($e !== null && $e['t'] == $now - 100 && $e['text'] === $err, 'notice newer than the last finished reload: error with its text and time');
touch($st, $now - 10);
clearstatcache(true, $st); /* filemtime() is cached, touch() does not reset it on every PHP version */
check(scg_filter_load_error($n, $st) === null, 'a later reload finished with "Done": resolved');
file_put_contents($st, "Initializing\n" . $err . "\n");
touch($st, $now - 10);
clearstatcache(true, $st); /* filemtime() is cached, touch() does not reset it on every PHP version */
check(scg_filter_load_error($n, $st) !== null, 'later status ends with an error, not "Done": still an error');
$n[$now - 5] = array('id' => 'filter_load', 'notice' => 'newest label &quot;id=1&quot; &amp;', 'category' => 'Filter Reload');
check(scg_filter_load_error($n, $st)['text'] === 'newest label "id=1" &', 'newest notice wins, HTML entities of the stored notice decoded');
@unlink($st);

/* Generate: a notice filed during the reload becomes an input error */
$s = scg_default_settings('simple');
$s['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'prio' => 'high', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'));
$TEST_NOTICES = array(time() => array('id' => 'filter_load', 'notice' => $err, 'category' => 'Filter Reload'));
$e = array(); $m = array();
ob_start(); scg_apply($s, $e, $m); ob_end_clean();
check((bool)array_filter($e, function ($x) use ($err) { return strpos($x, 'could not load the new firewall rules') !== false && strpos($x, $err) !== false; }),
	'Generate: rejected ruleset reported as an error with pfSense\'s text');
/* an old notice (before this reload) is not reported by Generate */
$TEST_NOTICES = array(time() - 3600 => array('id' => 'filter_load', 'notice' => $err, 'category' => 'Filter Reload'));
$e = array(); $m = array();
ob_start(); scg_apply($s, $e, $m); ob_end_clean();
check(!array_filter($e, function ($x) { return strpos($x, 'could not load') !== false; }), 'Generate: older notice is not blamed on this reload');
$TEST_NOTICES = array();
