<?php
/* Issue #22 Part G: Limiter Live with several active gateways (state per pair, ?longhist&gw=) */
require __DIR__ . '/_boot.php';
global $config;

function mlive_set($s) {
	global $config;
	$config['installedpackages']['shaperclassgen']['settings'] = base64_encode(json_encode($s));
}
/* Fake main status file of the parent process in mode "gateway" */
function mlive_status($gws, $primary) {
	if ($gws === null) {
		@unlink(SCG_AR_STATUS);
		return;
	}
	$main = ($primary !== null ? $gws[$primary] : array()) + array('multi' => true, 'primary' => $primary, 'gws' => $gws);
	$main['multi'] = true;
	$main['primary'] = $primary;
	$main['gws'] = $gws;
	file_put_contents(SCG_AR_STATUS, json_encode($main));
}
function mlive_gw($name, $state, $pair) {
	return array('gw' => $name, 'gwactive' => $name, 'gwpair' => $pair, 'gwstate' => $state, 'gwonline' => $state !== 'down',
		'gws' => array($name), 'threshold' => 30, 'dirs' => array(), 'hist' => array(), 'cuts' => array());
}

$orig = $config['installedpackages']['shaperclassgen']['settings'];
mlive_status(null, null);

$_GET['getstats'] = 1;
register_shutdown_function(function () use ($orig, $W) {
	global $config;
	ob_get_clean();

	$config['gateways'] = array(
		'gateway_item' => array(
			array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'gateway' => '192.0.2.1'),
			array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet', 'gateway' => '192.0.2.65'),
			array('name' => 'GW_SAT', 'interface' => 'opt1', 'ipprotocol' => 'inet', 'gateway' => '192.0.2.129'),
		),
	);
	$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_SAT' => 'down');
	$s = json_decode(base64_decode($orig), true);
	$s['mode'] = 'gateway';
	$s['gw'] = array(
		'GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
		'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
		'GW_SAT' => array('down' => 'Sat_Down', 'up' => 'Sat_Up', 'cap' => false, 'follow' => ''));
	mlive_set($s);
	putenv('FAKE_ROUTEIF=igb0');

	/* Without multi status: behaviour of part D (active/standby), no state fields */
	$c = scg_live_cfg();
	$p = (array)$c['pipes'];
	check($c['multi'] === false && !isset($p['LimDown']['state']) && $p['LimDown']['active'] && !$p['Backup_Down']['active'],
		'no multi status: active/standby as before');

	/* Several processes: WAN controls, LTE sleeps, SAT is down */
	mlive_status(array('GW_WAN' => mlive_gw('GW_WAN', 'control', 1), 'GW_LTE' => mlive_gw('GW_LTE', 'sleeping', 2),
		'GW_SAT' => mlive_gw('GW_SAT', 'down', 3)), 'GW_WAN');
	$c = scg_live_cfg();
	$p = (array)$c['pipes'];
	check($c['multi'] === true && $c['primary'] === 'GW_WAN' && $c['gwlist'] === array('GW_WAN', 'GW_LTE', 'GW_SAT'), 'multi: primary and gateway list');
	check($p['LimDown']['state'] === 'control' && $p['LimDown']['active'] && $p['LimUp']['gw'] === 'GW_WAN', 'pair 1 controlling');
	check($p['Backup_Down']['state'] === 'sleeping' && !$p['Backup_Down']['active'], 'pair 2 pings sleeping, not active');
	check($p['Sat_Up']['state'] === 'down' && !$p['Sat_Up']['active'], 'pair 3 gateway down');
	check($c['gwactive'] === 'GW_WAN' && $c['gwpair'] === 1, 'gwactive/gwpair = primary (compat)');

	/* Two gateways controlled at once */
	mlive_status(array('GW_WAN' => mlive_gw('GW_WAN', 'control', 1), 'GW_LTE' => mlive_gw('GW_LTE', 'control', 2)), 'GW_LTE');
	$c = scg_live_cfg();
	$p = (array)$c['pipes'];
	check($p['LimDown']['active'] && $p['Backup_Up']['active'] && $p['Sat_Down']['state'] === 'off' && !$p['Sat_Down']['active'],
		'two pairs active at once, pair without process off');
	check($c['primary'] === 'GW_LTE' && $c['gwpair'] === 2, 'primary on the backup line');

	/* Idle, paused and unknown states */
	mlive_status(array('GW_WAN' => mlive_gw('GW_WAN', 'idle', 1), 'GW_LTE' => mlive_gw('GW_LTE', 'paused', 2),
		'GW_SAT' => mlive_gw('GW_SAT', 'bogus', 3)), null);
	$p = (array)scg_live_cfg()['pipes'];
	check($p['LimDown']['state'] === 'idle' && $p['Backup_Down']['state'] === 'paused' && $p['Sat_Down']['state'] === 'off', 'idle / paused / unknown → off');

	/* Shared pair: the controlling process wins */
	check(scg_live_pair_state(array('A', 'B'), array('A' => array('gwstate' => 'idle'), 'B' => array('gwstate' => 'control'))) === array('B', 'control'),
		'shared pair: controlling gateway');
	check(scg_live_pair_state(array('A'), array()) === array(null, 'off'), 'no process: off');

	/* Gateway parameter of ?longhist */
	check(scg_live_gw_param('GW_LTE') === 'GW_LTE' && scg_live_gw_param('') === null && scg_live_gw_param('GW_NONE') === null
		&& scg_live_gw_param('../x') === null, 'gw parameter: only configured gateways');

	/* ?longhist&gw= reads the history of that gateway (separate PHP process, page exits after the answer) */
	$now = time();
	$fw = scg_ar_gw_path(SCG_AR_LONG, 'GW_LTE');
	file_put_contents($fw, json_encode(array('t' => $now - 120, 'l' => array(10, 12, 15, 14, 0, 1, 9))) . "\n");
	@unlink(SCG_AR_LONG);
	$cmd = function ($gw) use ($W) {
		return 'cd ' . escapeshellarg($W) . ' && SCG_GWMODE=1 Q_GW=' . escapeshellarg($gw) . ' php -r '
			. escapeshellarg('$_GET = array("longhist" => 1, "hours" => 1, "gw" => getenv("Q_GW")); require "status_limiters_live.php";');
	};
	$j = json_decode(shell_exec($cmd('GW_LTE')), true);
	check(is_array($j) && $j['gw'] === 'GW_LTE' && count($j['rows']) == 1 && $j['rows'][0]['l'][1] == 12, '?longhist&gw=GW_LTE: history of that gateway');
	$j = json_decode(shell_exec($cmd('')), true);
	check(is_array($j) && $j['gw'] === null && count($j['rows']) == 0, '?longhist without gw: shared history');
	@unlink($fw);

	mlive_status(null, null);
	putenv('FAKE_ROUTEIF');
	unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
	$config['installedpackages']['shaperclassgen']['settings'] = $orig;
});
ob_start();
require $W . '/status_limiters_live.php';
