<?php
/* 0.7.0 part F (Issue #22): Autorate page with several active gateways (state per gateway process) */
require __DIR__ . '/_boot.php';
$W = getenv('SCG_W') ?: __DIR__ . '/../.work';

/* Fake service files; previous contents are restored at the end */
$files = array(SCG_AR_STATUS, SCG_AR_PID, scg_ts_sel_path('GW_WAN'), scg_ts_sel_path('GW_LTE'), SCG_AR_TS_SEL);
$saved = array();
foreach ($files as $f) {
	$saved[$f] = file_exists($f) ? file_get_contents($f) : null;
	@unlink($f);
}

function gwproc($gw, $state, $down, $up, $ldown, $lup, $gws = null) {
	$dirs = array();
	foreach (array('down' => array($down, $ldown), 'up' => array($up, $lup)) as $d => $v) {
		$dirs[$d] = array('pipe' => 'X', 'num' => 1, 'shaper' => $v[0], 'achieved' => 0, 'min' => 1000, 'base' => $v[1], 'max' => $v[0] * 2,
			'learned' => $v[1], 'learnbase' => true, 'state' => 'idle', 'hold' => false);
	}
	return array('t' => microtime(true), 'dirs' => $dirs, 'mode' => 'socket', 'err' => '', 'gwmode' => true, 'gw' => $gw, 'gwactive' => $gw,
		'gws' => $gws ?? array($gw), 'gwpair' => 1, 'gwstate' => $state, 'gwonline' => $state !== 'down', 'bind' => '192.0.2.10', 'primary' => $gw === 'GW_WAN');
}
function mainstatus($gws, $multi = true) {
	$st = $gws['GW_WAN'] ?? reset($gws);
	if ($multi) {
		$st['multi'] = true;
		$st['primary'] = 'GW_WAN';
		$st['gws'] = $gws;
	}
	file_put_contents(SCG_AR_STATUS, json_encode($st));
}

/* Driver: renders the page in its own process with queues per gateway (stub: GW_WAN, GW_LTE with data cap, GW_VPN follows) */
$drv = "$W/run/multipage_drv.php";
file_put_contents($drv, '<?php
if (!function_exists("gettext")) { function gettext($s) { return $s; } }
$W = ' . var_export($W, true) . ';
require_once("$W/guiconfig.inc");
require_once("$W/scg.inc");
$in = json_decode(getenv("MPAGE"), true);
$s = scg_load_settings();
foreach ($in["gw"] as $k => $v) { $s["gw"][$k] = array_merge($s["gw"][$k], $v); }
$s["autorate"]["pingmode"] = "ts";
$s["autorate"]["gw"] = $in["ar"];
scg_store_settings($s);
$_POST = $in["post"];
if ($_POST) { $_SERVER["REQUEST_METHOD"] = "POST"; }
include "$W/firewall_shaper_autorate.php";
');
$ar = array('GW_WAN' => array('enable' => true, 'down' => array('min' => 50, 'base' => 400, 'max' => 800), 'up' => array('min' => 2, 'base' => 20, 'max' => 40)),
	'GW_LTE' => array('enable' => true, 'down' => array('min' => 2, 'base' => 20, 'max' => 50), 'up' => array('min' => 1, 'base' => 5, 'max' => 10)));
function render($gw = array(), $post = array(), $lang = 'en_US') {
	global $drv, $W, $ar;
	$in = array('gw' => $gw, 'ar' => $ar, 'post' => $post);
	$cmd = 'cd ' . escapeshellarg($W) . ' && SCG_GWMODE=1 SCG_LANG=' . $lang . ' MPAGE=' . escapeshellarg(json_encode($in)) . ' php ' . escapeshellarg($drv) . ' 2>&1';
	return (string)shell_exec($cmd);
}
function state_of($out, $gw) {
	return preg_match('/<span class="label label-(\w+) scg-gwstate" data-gw="' . $gw . '">([^<]*)</', $out, $m) ? array($m[1], $m[2]) : null;
}

file_put_contents(SCG_AR_PID, (string)getmypid());

/* Two processes: main line controls, backup line sleeps */
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000),
	'GW_LTE' => gwproc('GW_LTE', 'sleeping', 20000, 5000, 20000, 5000)));
$out = render();
check(!preg_match('/PHP (Fatal|Warning|Notice|Deprecated)/', $out), 'gateway mode with multi status renders without PHP errors');
check(strpos($out, 'Queues per gateway: 2 Autorate processes, 1 of them controlling (carrying traffic)') !== false && strpos($out, 'Active gateway') === false, 'status line: number of controlled gateways instead of the active gateway');
check(state_of($out, 'GW_WAN') === array('success', 'controlling'), 'GW_WAN: green "controlling"');
check(state_of($out, 'GW_LTE') === array('default', 'pings sleeping'), 'GW_LTE: "pings sleeping"');
check(strpos($out, '>standby<') === false && strpos($out, '>active<') === false, 'no active / standby labels');
check(strpos($out, '<b>640</b> Mbit/s <span class="text-muted">(learned 600)</span>') !== false && strpos($out, '<b>18.5</b>') !== false, 'current limit and learned base in Mbit/s');
check(strpos($out, 'Current selection for GW_WAN') !== false && strpos($out, 'Current selection for GW_LTE') === false, 'reflector selection only for the gateway without data cap');
check(strpos($out, 'name="ts_select_gw" value="GW_WAN"') !== false, 'own "Select reflectors now" per gateway');
check(strpos($out, 'whenever it is online or carries traffic') !== false, 'help text: every gateway is controlled when online or carrying traffic');

/* Both without cap: two selection blocks; states down / paused / missing process */
file_put_contents(scg_ts_sel_path('GW_LTE'), json_encode(array('t' => time(), 'country' => 'ZZ', 'tested' => 100, 'answered' => 80, 'src' => 'country',
	'chosen' => array(array('ip' => '198.51.100.7', 'rtt' => 21.5, 'descr' => 'Example net', 'city' => '')))));
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000), 'GW_LTE' => gwproc('GW_LTE', 'down', 20000, 5000, 20000, 5000)));
$nocap = array('GW_LTE' => array('cap' => false));
$out = render($nocap);
check(state_of($out, 'GW_LTE') === array('danger', 'gateway down'), 'GW_LTE: red "gateway down"');
check(strpos($out, 'Current selection for GW_LTE') !== false && strpos($out, '198.51.100.7') !== false && strpos($out, 'name="ts_select_gw" value="GW_LTE"') !== false, 'selection block per gateway with its own reflectors');
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'paused', 640000, 18500, 600000, 17000), 'GW_LTE' => gwproc('GW_LTE', 'idle', 20000, 5000, 20000, 5000)));
$out = render($nocap);
check(state_of($out, 'GW_WAN') === array('warning', 'paused') && state_of($out, 'GW_LTE') === array('default', 'idle'), 'states "paused" and "idle"');
check(strpos($out, 'Queues per gateway: 2 Autorate processes, 0 of them controlling (carrying traffic)') !== false, 'status line counts only controlling gateways');
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000)));
$out = render();
check(state_of($out, 'GW_LTE') === array('default', 'off'), 'no process for GW_LTE: "off"');

/* Shared limiter pair: the second gateway shows which process controls it */
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000, array('GW_WAN', 'GW_LTE'))));
$out = render(array('GW_LTE' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false)));
check(strpos($out, 'limiters controlled with GW_WAN') !== false, 'shared pair: "limiters controlled with GW_WAN"');

/* German */
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000), 'GW_LTE' => gwproc('GW_LTE', 'down', 20000, 5000, 20000, 5000)));
$out = render($nocap, array(), 'de_DE');
check(strpos($out, 'Queues pro Gateway: 2 Autorate-Prozesse, davon 1 regelnd (mit Verkehr)') !== false && state_of($out, 'GW_WAN') === array('success', 'regelt')
	&& strpos($out, 'Aktuelle Auswahl für GW_LTE') !== false, 'German texts');

/* Old service without "multi": active / standby as before */
mainstatus(array('GW_WAN' => gwproc('GW_WAN', 'control', 640000, 18500, 600000, 17000)), false);
$out = render();
check(!preg_match('/PHP (Fatal|Warning|Notice|Deprecated)/', $out) && strpos($out, '>active<') !== false && strpos($out, 'Active gateway') !== false
	&& strpos($out, 'gateways controlled') === false, 'old service without multi: active / standby');

/* Service stopped: every gateway "off" */
@unlink(SCG_AR_STATUS);
@unlink(SCG_AR_PID);
$out = render();
check(!preg_match('/PHP (Fatal|Warning|Notice|Deprecated)/', $out) && state_of($out, 'GW_WAN') === array('default', 'off') && state_of($out, 'GW_LTE') === array('default', 'off'), 'service stopped: "off"');

/* POST ts_select_gw: only gateways without data cap start a selection (redirect = no page output) */
$out = render(array(), array('act' => 'tsselect', 'ts_select_gw' => 'GW_LTE'));
check(strpos($out, 'Autorate per gateway') !== false, 'selection for a data-cap gateway is refused');
$out = render(array(), array('act' => 'tsselect', 'ts_select_gw' => 'GW_NONE'));
check(strpos($out, 'Autorate per gateway') !== false, 'selection for an unknown gateway is refused');
$out = render(array(), array('act' => 'tsselect', 'ts_select_gw' => 'GW_WAN'));
check(trim($out) === '', 'selection for GW_WAN starts and redirects');

@unlink($drv);
foreach ($saved as $f => $c) {
	if ($c === null) {
		@unlink($f);
	} else {
		file_put_contents($f, $c);
	}
}
