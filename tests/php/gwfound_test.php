<?php
/* 0.7.0 foundation: gateways, groups, active member, limiter pairs, names */
require __DIR__ . '/_boot.php';
global $config;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
		array('name' => 'GW_LTE', 'interface' => 'opt2', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_LTE|2|address', 'GW_WAN|1|address'))),
);
$gws = scg_gateways();
check(array_keys($gws) === array('GW_WAN', 'GW_VPN', 'GW_LTE') && $gws['GW_WAN']['real'] === 'igb0' && $gws['GW_VPN']['kind'] === 'vpn'
	&& $gws['GW_LTE']['if'] === 'opt2' && $gws['GW_WAN']['default'], 'gateways with interface, kind and default flag');
check(scg_gateway_groups() === array('GRP_FAILOVER' => array('GW_WAN' => 1, 'GW_LTE' => 2)), 'group members ordered by tier');
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online');
check(scg_gw_group_active('GRP_FAILOVER') === 'GW_WAN', 'tier 1 active');
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'down', 'GW_LTE' => 'online');
check(scg_gw_group_active('GRP_FAILOVER') === 'GW_LTE', 'tier 1 down: tier 2 active');
$s = scg_load_settings();
check($s['mode'] === 'single' && $s['gw'] === array(), 'defaults: single mode, no gateway limiters');
$s['gw'] = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => true, 'follow' => ''),
	'GW_VPN' => array('down' => '', 'up' => '', 'cap' => false, 'follow' => 'GRP_FAILOVER'));
$p = scg_gw_pairs($s);
check(count($p) == 2 && $p[1]['down'] === 'LimDown' && $p[1]['gws'] === array('GW_WAN') && $p[2]['gws'] === array('GW_LTE'), 'one pair per limiter combination');
check(scg_gw_pair_of($s, 'GW_VPN', 'GW_WAN') === 1 && scg_gw_pair_of($s, 'GW_VPN') === 2, 'VPN follows the active group member');
check(scg_gw_cap($s, 'GW_LTE') && !scg_gw_cap($s, 'GW_WAN'), 'data cap flag');
check(scg_qname_gw('down', 2, 'ILAN', 'qDefault') === 'D2_ILAN_qDefault' && scg_pftag('ILAN', 'qDefault') === 'SCG_ILAN_qDefault', 'names');
check(scg_tag_suggest('I_KELLERRECHTS') === 'IKELLERREC' && scg_tag_suggest('i_lan') === 'ILAN', 'tag suggestion from the interface name');
unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
