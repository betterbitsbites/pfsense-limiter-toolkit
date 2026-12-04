<?php
/* 0.7.0 Part B: Class Generator page in mode "gateway" (validation, form parsing, rendering) */
require __DIR__ . '/_boot.php';
global $config;
$gwcfg = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
		array('name' => 'GW_LTE', 'interface' => 'opt2', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$config['gateways'] = $gwcfg;
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');

function gwv($s) {
	$e = array();
	$n = scg_validate_gw($s, $e);
	return array($n, $e);
}
function has($errs, $needle) {
	foreach ($errs as $e) {
		if (strpos($e, $needle) !== false) {
			return true;
		}
	}
	return false;
}

$base = scg_load_settings();
$base['mode'] = 'gateway';
$good = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'));

$s = $base; $s['gw'] = $good;
list($n, $e) = gwv($s);
check($n == 2 && $e === array(), 'valid: two gateways with limiters, VPN follows the group');

$s = $base; $s['gw'] = $good; $s['gw']['GW_LTE']['up'] = '';
list($n, $e) = gwv($s);
check(has($e, 'GW_LTE: select a download and an upload limiter'), 'only one limiter: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_LTE']['up'] = 'Backup_Down';
list($n, $e) = gwv($s);
check(has($e, 'GW_LTE: download and upload limiter must be different'), 'same limiter for both directions: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_LTE']['down'] = 'Missing';
list($n, $e) = gwv($s);
check(has($e, 'GW_LTE: limiter "Missing" does not exist'), 'unknown limiter: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_LTE'] = array('down' => 'LimUp', 'up' => 'Backup_Up', 'cap' => false, 'follow' => '');
list($n, $e) = gwv($s);
check(has($e, 'Limiter "LimUp" is used for download on one gateway and for upload on another'), 'limiter as download and upload on different gateways: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_LTE']['follow'] = 'GRP_FAILOVER';
list($n, $e) = gwv($s);
check(has($e, 'GW_LTE: only VPN gateways can follow'), 'follow on a WAN gateway: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_VPN']['follow'] = 'GRP_NONE';
list($n, $e) = gwv($s);
check(has($e, 'GW_VPN: gateway group "GRP_NONE" does not exist'), 'follow to an unknown group: error');

$s = $base; $s['gw'] = array('GW_VPN' => $good['GW_VPN']);
list($n, $e) = gwv($s);
check($n == 0 && has($e, 'at least one gateway'), 'no gateway with limiters: error');

$s = $base; $s['gw'] = $good; $s['gw']['GW_GONE'] = array('down' => 'X', 'up' => '', 'cap' => false, 'follow' => '');
list($n, $e) = gwv($s);
check($e === array(), 'entries of gateways that no longer exist are ignored');

$s = $base; $s['gw'] = $good;
$s['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'ILAN', 'factor' => 0.5),
	array('if' => 'opt1', 'enable' => true, 'tag' => 'ilan', 'factor' => 0.5),
	array('if' => 'opt3', 'enable' => true, 'tag' => 'BAD_TAG', 'factor' => 0.5),
	array('if' => 'opt4', 'enable' => false, 'tag' => '', 'factor' => 0.5));
list($n, $e) = gwv($s);
check(has($e, 'Tag "ilan" is used twice') && has($e, 'Tag for opt3') && !has($e, 'opt4'), 'tags unique and [A-Za-z0-9]{1,10}, disabled rows ignored');

/* scg_validate: no limiters per interface needed in mode gateway, still needed in mode single */
$s = $base; $s['gw'] = $good;
$s['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'ILAN', 'factor' => 0.5, 'down' => '', 'up' => ''));
$e = array();
scg_validate($s, $e);
check(!has($e, 'limiter selected'), 'gateway mode: interface rows without limiters are valid');
$s['mode'] = 'single';
$e = array();
scg_validate($s, $e);
check(has($e, 'No valid download limiter selected for lan'), 'single mode: interface limiters still required');

/* Form parsing */
$post = array('gw_down' => array('GW_WAN' => 'LimDown', 'GW_LTE' => 'Backup_Down', 'GW_VPN' => 'follow:GRP_FAILOVER'),
	'gw_up' => array('GW_WAN' => 'LimUp', 'GW_LTE' => 'Backup_Up', 'GW_VPN' => 'LimUp'),
	'gw_cap' => array('GW_LTE' => '1', 'GW_VPN' => '1'));
$gw = scg_gw_parse_post(array('gw' => array('GW_OLD' => array('down' => 'A', 'up' => 'B'))), $post);
check($gw['GW_WAN'] === array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => '')
	&& $gw['GW_LTE']['cap'] === true
	&& $gw['GW_VPN'] === array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER')
	&& isset($gw['GW_OLD']), 'form: limiters, data cap only on WAN, follow on VPN, unknown gateways kept');

/* "now: down / up" for a following VPN gateway */
$s = $base; $s['gw'] = $good;
check(scg_gw_follow_now($s, 'GRP_FAILOVER') === array('LimDown', 'LimUp'), 'follow: tier 1 online uses its limiters');
check(scg_gw_follow_now($s, 'GRP_FAILOVER', array('GW_WAN' => 'down', 'GW_LTE' => 'online')) === array('Backup_Down', 'Backup_Up'), 'follow: tier 1 down uses the backup limiters');

/* Rendering: the page runs in its own PHP process (functions of the page) */
$W = getenv('SCG_W') ?: __DIR__ . '/../.work';
$drv = "$W/run/gwpage_drv.php";
file_put_contents($drv, '<?php
if (!function_exists("gettext")) { function gettext($s) { return $s; } }
$W = ' . var_export($W, true) . ';
require_once("$W/guiconfig.inc");
require_once("$W/scg.inc");
$in = json_decode(getenv("GWPAGE"), true);
$config["gateways"] = $in["gateways"];
$GLOBALS["FAKE_GWSTATUS"] = $in["status"];
if (isset($in["rules"])) { $config["filter"]["rule"] = $in["rules"]; }
$s = scg_load_settings();
$s["mode"] = $in["mode"];
$s["gw"] = $in["gw"];
scg_store_settings($s);
$_POST = $in["post"];
if ($_POST) { $_SERVER["REQUEST_METHOD"] = "POST"; }
include "$W/firewall_shaper_classgen.php";
$s = scg_load_settings();
echo "\nSTORED " . json_encode(array("mode" => $s["mode"], "gw" => $s["gw"], "vlans" => $s["vlans"])) . "\n";
');
function render($mode, $gw, $post = array(), $rules = null) {
	global $gwcfg, $drv, $W;
	$in = array('gateways' => $gwcfg, 'status' => array('GW_WAN' => 'down', 'GW_LTE' => 'online', 'GW_VPN' => 'online'),
		'mode' => $mode, 'gw' => $gw, 'post' => $post);
	if ($rules !== null) {
		$in['rules'] = $rules;
	}
	$cmd = 'cd ' . escapeshellarg($W) . ' && GWPAGE=' . escapeshellarg(json_encode($in)) . ' php ' . escapeshellarg($drv) . ' 2>&1';
	return shell_exec($cmd);
}
$out = render('gateway', $good);
check(strpos($out, 'Limiters per gateway') !== false && strpos($out, 'name="gw_down[GW_WAN]"') !== false, 'gateway mode: table of limiters per gateway');
check(strpos($out, 'name="gw_cap[GW_LTE]"') !== false && strpos($out, 'name="gw_cap[GW_VPN]"') === false, 'data cap checkbox only on WAN rows');
check(strpos($out, 'value="follow:GRP_FAILOVER"') !== false && strpos($out, 'now: Backup_Down / Backup_Up') !== false, 'VPN row follows the group, shows the limiters of the active member');
check(strpos($out, 'standby in GRP_FAILOVER (tier 1)') !== false && strpos($out, 'active in GRP_FAILOVER') !== false, 'status: active member and standby with tier');
check(strpos($out, 'by gateway') !== false && strpos($out, '<select class="form-control" name="vl_down[lan]"') === false, 'interface table: no limiter columns');
check(strpos($out, 'name="vl_tag[opt2]"') === false && strpos($out, 'name="vl_tag[lan]"') !== false, 'WAN member of a gateway group is not offered as interface');
check(!preg_match('/PHP (Fatal|Warning|Notice)/', $out), 'gateway mode renders without PHP errors');
check(strpos($out, 'Orphaned objects') === false, 'no orphan panel without orphaned objects');
/* orphaned gateway rule of a deleted gateway (issue #35) */
$orule = array('type' => 'match', 'interface' => 'wan', 'floating' => 'yes', 'descr' => SCG_RTAG3 . 'GW_OLD ILAN_qDefault', 'scg' => 'yes', 'scg_gw' => 'GW_OLD');
$out = render('gateway', $good + array('GW_OLD' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => '')), array(), array($orule));
check(strpos($out, 'Orphaned objects') !== false && strpos($out, 'gateway GW_OLD') !== false && strpos($out, 'value="orphans"') !== false
	&& !preg_match('/PHP (Fatal|Warning|Notice)/', $out), 'orphan panel names the deleted gateway, offers removal');
$out = render('single', array());
check(strpos($out, 'Limiters per gateway') === false && strpos($out, 'name="vl_down[lan]"') !== false && strpos($out, 'name="vl_tag[opt2]"') !== false, 'single mode: page as before');

/* Switching to gateway mode saves even without gateway limiters */
$post = array('act' => 'save', 'mode' => 'gateway', 'scheme' => scg_scheme($base),
	'localnets' => '10.0.0.0/8 192.168.0.0/16', 'aliasname' => 'SCG_LOCALNETS',
	'vl_enable' => array('lan' => '1', 'opt2' => '1'), 'vl_tag' => array('lan' => 'ILAN', 'opt1' => 'IIOT', 'opt2' => 'IGUEST', 'opt3' => 'IDMZ'),
	'vl_prio' => array('lan' => 'mid', 'opt1' => 'low', 'opt2' => 'low', 'opt3' => 'low'),
	'vl_down' => array('lan' => 'LimDown'), 'vl_up' => array('lan' => 'LimUp'));
$out = render('single', array(), $post);
preg_match('/^STORED (.*)$/m', $out, $m);
$st = json_decode($m[1] ?? 'null', true);
$opt2 = null;
foreach ((array)($st['vlans'] ?? array()) as $v) {
	if ($v['if'] == 'opt2') {
		$opt2 = $v;
	}
}
check(strpos($out, 'shaping mode changed to gateway') !== false && ($st['mode'] ?? '') === 'gateway', 'mode switch is saved');
check($opt2 !== null && empty($opt2['enable']), 'gateway mode: WAN member of a gateway group is disabled as interface');
if (function_exists('scg_gw_prefill')) {
	check(is_array($st['gw']) && $st['gw'] !== array(), 'first switch prefills the limiters per gateway');
}
$post['act'] = 'save';
$post['gw_present'] = '1';
$post['gw_down'] = array('GW_WAN' => 'LimDown', 'GW_LTE' => '', 'GW_VPN' => '');
$post['gw_up'] = array('GW_WAN' => '', 'GW_LTE' => '', 'GW_VPN' => '');
$out = render('gateway', $good, $post);
check(strpos($out, 'GW_WAN: select a download and an upload limiter') !== false && strpos($out, 'WRITE_CONFIG') === false, 'invalid gateway limiters are not saved');
@unlink($drv);

unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
