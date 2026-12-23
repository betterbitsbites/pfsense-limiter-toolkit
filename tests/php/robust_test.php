<?php
/* No ping answers (blind), queue length limit, priority factor, damaged history and speed test lines */
require __DIR__ . '/_boot.php';
require_once((getenv('SCG_W') ?: __DIR__ . '/../.work') . '/scg_st.inc');

/* --- Autorate without any ping answer under load: limits are not raised, nothing is learned --- */
$cfg = scg_ar_settings();
$cfg['enable'] = true;
$cfg['reflectors'] = '192.0.2.1';
$cfg['idlemode'] = 'learned';
$cfg['learnbase'] = true;
$cfg['down'] = array('pipe' => 'LimDown', 'min' => 10, 'base' => 50, 'max' => 100);
$cfg['up'] = array('pipe' => 'LimUp', 'min' => 1, 'base' => 10, 'max' => 20);
$ar = new SCGAutorate($cfg, array('refl' => array('192.0.2.1' => 12)));
$ar->resolve(array(3 => array('name' => 'LimDown'), 4 => array('name' => 'LimUp')));
$t = 1000.0;
$bd = $bu = 0.0;
$run = function ($secs, $answers) use ($ar, &$t, &$bd, &$bu) {
	for ($end = $t + $secs; $t < $end; $t += 0.5) {
		if ($answers) {
			$ar->onRtt('192.0.2.1', 14, $t);
		}
		/* full load in both directions */
		$bd += $ar->dirs['down']['shaper'] / 8 * 500;
		$bu += $ar->dirs['up']['shaper'] / 8 * 500;
		$ar->tick($t, array(3 => array('bw' => $ar->dirs['down']['shaper'] * 1000, 'bytes' => 0), 4 => array('bw' => $ar->dirs['up']['shaper'] * 1000, 'bytes' => 0)),
			array('down' => $bd, 'up' => $bu));
	}
};
$run(3, true);
$d0 = $ar->dirs['down']['shaper'];
$l0 = $ar->dirs['down']['learned'];
check(!$ar->blind, 'answers: not blind');
$run(60, false);
check($ar->blind, 'no answers for 60 s: blind');
check($ar->dirs['down']['shaper'] <= max($d0, 50000) + 1, sprintf('blind under load: download not raised above the idle value (%.0f -> %.0f kbit/s)', $d0, $ar->dirs['down']['shaper']));
check($ar->dirs['down']['learned'] <= $l0 + 1, 'blind: learned base not raised');
check($ar->dirs['down']['state'] === 'no_answer', 'state no_answer');
$st = $ar->status('socket');
check($st['blind'] === true, 'status: blind');
check(scg_ar_state_text('no_answer') === 'no ping answers, limit at the idle value', 'state text');
$run(20, true);
check(!$ar->blind && $ar->dirs['down']['shaper'] > $d0, 'answers again: control resumes and raises under load');

/* the speed test pause and a sleeping data-volume gateway are not "blind" */
$ar2 = new SCGAutorate($cfg, array());
$ar2->resolve(array(3 => array('name' => 'LimDown'), 4 => array('name' => 'LimUp')));
$ar2->paused = true;
for ($tt = 1000.0; $tt < 1020; $tt += 0.5) {
	$ar2->tick($tt, array(3 => array('bw' => 50000000, 'bytes' => 0), 4 => array('bw' => 10000000, 'bytes' => 0)), array('down' => 0, 'up' => 0));
}
check(!$ar2->blind, 'paused (speed test): not blind');

/* --- queue length: 1..SCG_QLIMIT_MAX, stored values above are capped --- */
$s = scg_load_settings();
$c0 = array_keys($s['classes'])[0];
foreach (array('99999999999' => false, '10001' => false, '10000' => true, '1000' => true, '0' => false, '' => true) as $v => $ok) {
	$s2 = $s;
	$s2['classes'][$c0]['qlimit'] = (string)$v;
	$e = array();
	scg_validate($s2, $e);
	$has = (bool)array_filter($e, function ($m) { return strpos($m, 'Queue length') !== false; });
	check($has === !$ok, "queue length '{$v}' " . ($ok ? 'accepted' : 'rejected'));
}
check(scg_class_qlimit(array('qlimit' => '99999999999', 'aqm' => 'codel')) === (string)SCG_QLIMIT_MAX, 'old stored value capped at ' . SCG_QLIMIT_MAX);

/* --- priority factor below 0.01 rejected, message names the interface by its description --- */
$s2 = $s;
foreach ($s2['vlans'] as $i => $v) {
	if ($v['if'] === 'lan') {
		$s2['vlans'][$i]['enable'] = true;
		$s2['vlans'][$i]['factor'] = 0.001;
	}
}
$e = array();
scg_validate($s2, $e);
check((bool)array_filter($e, function ($m) { return strpos($m, 'Priority factor for LAN') !== false; }), 'factor 0.001 rejected, message names LAN (not lan)');

/* --- damaged minute history: bad lines skipped, wrong types dropped, no fatal error --- */
$f = scg_ar_gw_path(SCG_AR_LONG, 'TESTGW');
$now = time();
file_put_contents($f, implode("\n", array(
	json_encode(array('t' => $now - 300, 'l' => array(10, 12, 20, 15, 0, 100, 11), 'd' => array(5000, 1, 2), 'u' => array(1000, 0, 0), 'mx' => array('down' => 9000, 'up' => 2000))),
	'garbage line {{{',
	json_encode(array('t' => 'x', 'l' => 'str', 'd' => null)),
	json_encode(array('t' => $now - 240, 'l' => 'str', 'd' => array('a', 'b', 'c'), 'u' => array(1000, 0, 0), 'mx' => 5)),
	'{"t":' . ($now - 180) . ',"l":[1,2',
	json_encode(array('t' => $now - 120, 'l' => array(10, 12, 20, 15, 0, 100, 11), 'd' => array(6000, 1, 2))),
)) . "\n");
$rows = scg_ar_long_read(0, 'TESTGW');
check(count($rows) === 3, 'history: 3 usable lines of 6 (' . count($rows) . ')');
check(!isset($rows[1]['l']) && !isset($rows[1]['d']) && isset($rows[1]['u']) && !isset($rows[1]['mx']), 'history: wrong types dropped, rest kept');
$ser = scg_ar_long_series(48, 'TESTGW');
check(is_array($ser) && count($ser['rows']) >= 1, 'history 48 h: series without fatal error');
@unlink($f);

/* --- damaged speed test lines --- */
@unlink(SCG_ST_DB);
file_put_contents(SCG_ST_DB, implode("\n", array(
	json_encode(array('t' => $now - 100, 'down' => 90.5, 'up' => 18.1, 'ping' => array('avg' => 20, 'p95' => 'x'))),
	'not json',
	json_encode(array('t' => 'abc', 'down' => 'x')),
	json_encode(array('t' => $now - 50, 'down' => 'x', 'up' => 17, 'ping' => 'bad')),
)) . "\n");
$res = scg_st_results(0);
check(count($res) === 2, 'speed test: 2 usable results of 4');
check($res[0]['ping']['p95'] === null && $res[0]['down'] == 90.5, 'speed test: bad ping value -> null, rest kept');
check(!isset($res[1]['down']) && !isset($res[1]['ping']) && $res[1]['up'] == 17, 'speed test: non-numeric throughput and ping block removed');
@unlink(SCG_ST_DB);

/* --- the upload chunk is removed after a test --- */
@file_put_contents(SCG_ST_FILE, 'x');
scg_st_remove_file();
check(!file_exists(SCG_ST_FILE), 'speed test upload chunk removed');



/* --- fixed device addresses: rule IP version follows the address (IPv4 in an inet6 rule breaks the whole pf ruleset) --- */
check(scg_addr_ipproto('198.51.100.10') === 'inet' && scg_addr_ipproto('192.0.2.0/24') === 'inet' && scg_addr_ipproto('2001:db8::1') === 'inet6'
	&& scg_addr_ipproto('2001:db8::/64') === 'inet6' && scg_addr_ipproto('SOME_ALIAS') === 'inet46', 'IP version from address');
foreach (array('simple', 'classic') as $sch) {
	foreach (array(true, false) as $udp) {
		$s2 = scg_switch_scheme(scg_load_settings(), $sch);
		$s2['voip'] = array('enable' => true, 'provider' => 'Asterisk', 'address' => '192.0.2.10');
		$s2['penalty'] = '2001:db8::5';
		$s2['devudp'] = $udp;
		$bad = array();
		foreach (scg_build_plan($s2)['rules'] as $r) {
			$src = $r['source']['address'] ?? '';
			$v4 = filter_var(explode('/', $src)[0], FILTER_VALIDATE_IP, FILTER_FLAG_IPV4) !== false;
			$v6 = filter_var(explode('/', $src)[0], FILTER_VALIDATE_IP, FILTER_FLAG_IPV6) !== false;
			if (($v4 && $r['ipprotocol'] !== 'inet') || ($v6 && $r['ipprotocol'] !== 'inet6')) {
				$bad[] = $r['descr'] . ' ' . $r['ipprotocol'];
			}
		}
		check(!$bad, "scheme {$sch}, UDP only " . ($udp ? 'on' : 'off') . ': device rules match the address family' . ($bad ? ' (' . implode('; ', array_slice($bad, 0, 2)) . ')' : ''));
	}
}
