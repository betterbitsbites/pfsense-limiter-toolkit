<?php
/* VPN gateway follows the default gateway of pfSense (group, single gateway, automatic) */
require __DIR__ . '/_boot.php';
global $config;
$savedgw = $config['gateways'] ?? null;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
		array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
	'defaultgw4' => 'GRP_FAILOVER',
);
$st = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
check(scg_gw_group_active(SCG_GW_DEFAULT, $st) === 'GW_WAN', 'default = group: its active member (tier 1)');
$st['GW_WAN'] = 'down';
check(scg_gw_group_active(SCG_GW_DEFAULT, $st) === 'GW_LTE', 'default = group, tier 1 down: tier 2');
$config['gateways']['defaultgw4'] = 'GW_LTE';
check(scg_gw_group_active(SCG_GW_DEFAULT, $st) === 'GW_LTE', 'default = single gateway');
$config['gateways']['defaultgw4'] = '';
putenv('FAKE_ROUTEIF=igb1.30');
check(scg_gw_group_active(SCG_GW_DEFAULT, $st) === 'GW_LTE', 'automatic: gateway of the current default route');
putenv('FAKE_ROUTEIF=igb0');
check(scg_gw_group_active(SCG_GW_DEFAULT, $st) === 'GW_WAN', 'automatic: default route moved');
putenv('FAKE_ROUTEIF');

$config['gateways']['defaultgw4'] = 'GRP_FAILOVER';
$s = scg_load_settings();
$s['mode'] = 'gateway';
$s['gw'] = array(
	'GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => false, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => SCG_GW_DEFAULT),
);
$e = array();
scg_validate_gw($s, $e);
check(!array_filter($e, function($x) { return strpos($x, 'GW_VPN') !== false; }), 'validation accepts the default gateway as follow target');
$st = array('GW_WAN' => 'online', 'GW_LTE' => 'online', 'GW_VPN' => 'online');
$p = scg_build_plan($s, $st);
check($p['follow'] === array('GW_VPN' => 1), 'plan: VPN uses pair 1 (default group, tier 1)');
$st['GW_WAN'] = 'down';
$p = scg_build_plan($s, $st);
check($p['follow'] === array('GW_VPN' => 2), 'plan: default group failed over -> pair 2');
check(scg_gw_follow_now($s, SCG_GW_DEFAULT, $st) === array('Backup_Down', 'Backup_Up'), '"now" text: limiters of the active member');
$p = scg_gw_parse_post($s, array('gw_down' => array('GW_VPN' => 'follow:' . SCG_GW_DEFAULT, 'GW_WAN' => 'LimDown', 'GW_LTE' => 'Backup_Down'),
	'gw_up' => array('GW_WAN' => 'LimUp', 'GW_LTE' => 'Backup_Up')));
check(($p['GW_VPN']['follow'] ?? '') === SCG_GW_DEFAULT, 'form value follow:@default stored');
if ($savedgw === null) { unset($config['gateways']); } else { $config['gateways'] = $savedgw; }
