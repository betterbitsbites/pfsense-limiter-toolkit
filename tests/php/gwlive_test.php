<?php
/* 0.7.0 Part D: Limiter Live with queues per gateway (scg_live_cfg, active pair, ?getstats) */
require __DIR__ . '/_boot.php';
global $config;

function gwlive_set($s) {
	global $config;
	$config['installedpackages']['shaperclassgen']['settings'] = base64_encode(json_encode($s));
}
function gwlive_status($st) {
	$f = SCG_AR_STATUS;
	if ($st === null) {
		@unlink($f);
	} else {
		file_put_contents($f, json_encode($st));
	}
}

$orig = $config['installedpackages']['shaperclassgen']['settings'];
gwlive_status(null);

/* The page answers ?getstats with JSON and exits; the checks run afterwards */
$_GET['getstats'] = 1;
register_shutdown_function(function () use ($orig) {
	global $config;
	$out = ob_get_clean();

	/* Mode single: unchanged (limiters of the interfaces and of Autorate, no gateway data) */
	gwlive_set(json_decode(base64_decode($orig), true));
	$c = scg_live_cfg();
	check(!isset($c['mode']) && !isset($c['pipes']) && array_keys((array)$c['down']) === array('LimDown') && array_keys((array)$c['up']) === array('LimUp'),
		'single: limiters as before, no gateway fields');

	/* Mode gateway with generic gateways */
	$config['gateways'] = array(
		'gateway_item' => array(
			array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'gateway' => '192.0.2.1'),
			array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet', 'gateway' => '198.51.100.1'),
			array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet', 'gateway' => '203.0.113.1'),
		),
		'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
	);
	$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
	$s = json_decode(base64_decode($orig), true);
	$s['mode'] = 'gateway';
	$s['vlans'][0]['down'] = 'Backup_Down';   /* per-interface limiters are ignored in this mode */
	$s['gw'] = array(
		'GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
		'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
		'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'));
	gwlive_set($s);

	putenv('FAKE_ROUTEIF=igb0');
	$c = scg_live_cfg();
	$p = (array)$c['pipes'];
	check($c['mode'] === 'gateway' && array_keys((array)$c['down']) === array('LimDown', 'Backup_Down') && array_keys((array)$c['up']) === array('LimUp', 'Backup_Up'),
		'gateway: DOWNPIPES/UPPIPES = limiters of all pairs');
	check($p['LimDown']['gws'] === array('GW_WAN') && $p['LimDown']['pair'] === 1 && $p['LimDown']['dir'] === 'down' && $p['Backup_Up']['gws'] === array('GW_LTE')
		&& $p['Backup_Up']['dir'] === 'up', 'gateway names and pair per limiter');
	check($c['gwactive'] === 'GW_WAN' && $c['gwpair'] === 1 && $p['LimDown']['active'] && $p['LimUp']['active'] && !$p['Backup_Down']['active'],
		'default route on the WAN: pair 1 active, pair 2 standby');

	putenv('FAKE_ROUTEIF=igb1.30');
	$c = scg_live_cfg();
	$p = (array)$c['pipes'];
	check($c['gwactive'] === 'GW_LTE' && $c['gwpair'] === 2 && $p['Backup_Down']['active'] && !$p['LimUp']['active'], 'default route on the backup line: pair 2 active');

	/* Default route through the tunnel: the VPN follows the active group member */
	putenv('FAKE_ROUTEIF=ovpnc1');
	$c = scg_live_cfg();
	check($c['gwactive'] === 'GW_VPN' && $c['gwpair'] === 1, 'default route through a following VPN: pair of the active group member');

	/* Route unknown: default gateway group of the configuration */
	putenv('FAKE_ROUTEIF=none0');
	$config['gateways']['defaultgw4'] = 'GRP_FAILOVER';
	$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'down', 'GW_LTE' => 'online');
	$c = scg_live_cfg();
	check($c['gwactive'] === 'GW_LTE' && $c['gwpair'] === 2, 'no route: active member of the default gateway group');

	/* Autorate status wins */
	gwlive_status(array('gwmode' => true, 'gwactive' => 'GW_WAN', 'gwpair' => 1, 'gwcap' => false, 'sleeping' => false));
	$c = scg_live_cfg();
	check($c['gwactive'] === 'GW_WAN' && $c['gwpair'] === 1 && ((array)$c['pipes'])['LimDown']['active'], 'active pair from the Autorate status');
	gwlive_status(array('gwactive' => 'GW_LTE'));
	check(scg_live_cfg()['gwpair'] === 2, 'status without gwpair: pair of the gateway');
	gwlive_status(null);

	/* No gateway with limiters: nothing active, no error */
	$s['gw'] = array();
	gwlive_set($s);
	$c = scg_live_cfg();
	check($c['gwpair'] === null && count((array)$c['pipes']) == 0 && count((array)$c['down']) == 0, 'gateway mode without pairs: empty');

	/* ?getstats answered with JSON (mode single, as set when the page was included) */
	$j = json_decode($out, true);
	check(is_array($j) && isset($j['pipes'], $j['cfg']['down']) && !isset($j['cfg']['mode']), '?getstats returns JSON with cfg');

	putenv('FAKE_ROUTEIF');
	unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
	$config['installedpackages']['shaperclassgen']['settings'] = $orig;
});
ob_start();
require $W . '/status_limiters_live.php';
