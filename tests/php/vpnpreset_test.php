<?php
/* VPN gateways: transport detection and preset (issue #29) */
require __DIR__ . '/_boot.php';
global $config;
$savedgw = $config['gateways'] ?? null;
$savedovpn = $config['openvpn'] ?? null;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_LTE', 'interface' => 'opt3', 'ipprotocol' => 'inet'),
		array('name' => 'GW_VPN', 'interface' => 'opt5', 'ipprotocol' => 'inet'),
	),
	'gateway_group' => array(array('name' => 'GRP_FAILOVER', 'item' => array('GW_WAN|1|address', 'GW_LTE|2|address'))),
);
$gws = scg_gateways();
$cur = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''));

$config['openvpn'] = array('openvpn-client' => array(array('vpnid' => '1', 'interface' => 'GRP_FAILOVER')));
$t = scg_gw_vpn_transport($gws['GW_VPN'], $gws);
check($t['type'] === 'openvpn' && $t['follow'] === 'GRP_FAILOVER', 'OpenVPN over a group: follow the group');
check(scg_gw_vpn_preset('GW_VPN', $cur, $gws)['follow'] === 'GRP_FAILOVER', 'preset follows the group');

$config['openvpn']['openvpn-client'][0]['interface'] = 'any';
$t = scg_gw_vpn_transport($gws['GW_VPN'], $gws);
check($t['bind'] === 'any' && $t['follow'] === SCG_GW_DEFAULT, 'OpenVPN on any: follow the default gateway');

$config['openvpn']['openvpn-client'][0]['interface'] = 'wan';
$p = scg_gw_vpn_preset('GW_VPN', $cur, $gws);
check($p['follow'] === '' && $p['down'] === 'LimDown' && $p['up'] === 'LimUp', 'OpenVPN bound to WAN: shares its limiters');

$config['openvpn']['openvpn-client'][0]['vpnid'] = '7';
check(scg_gw_vpn_transport($gws['GW_VPN'], $gws)['follow'] === SCG_GW_DEFAULT, 'unknown client: default gateway');

check(scg_gw_vpn_transport(array('real' => 'tun_wg1'), $gws) === array('type' => 'wireguard', 'bind' => '', 'follow' => SCG_GW_DEFAULT, 'gw' => '', 'server' => false), 'WireGuard: default gateway');

/* OpenVPN server (issue #30): detected, preset not shaped */
$config['openvpn']['openvpn-server'] = array(array('vpnid' => '12', 'interface' => 'wan'));
$srv = array('real' => 'ovpns12', 'kind' => 'vpn');
$t = scg_gw_vpn_transport($srv, $gws);
check($t['server'] && $t['gw'] === 'GW_WAN', 'OpenVPN server bound to WAN detected');
$gws2 = $gws + array('GW_SRV' => $srv);
$p = scg_gw_vpn_preset('GW_SRV', $cur, $gws2);
check($p === array('down' => '', 'up' => '', 'cap' => false, 'follow' => ''), 'OpenVPN server: preset not shaped');

$config['openvpn']['openvpn-client'][0] = array('vpnid' => '1', 'interface' => 'GRP_FAILOVER');
$s = scg_load_settings();
$pf = scg_gw_prefill($s);
check(($pf['GW_VPN']['follow'] ?? '') === 'GRP_FAILOVER', 'first run: VPN gateway preset follows the group');
check(($pf['GW_LTE']['down'] ?? 'x') === '', 'first run: backup WAN stays empty');

/* new install (issue #31): queues per gateway, VPN preset */
$savedset = scg_cfg_get(SCG_CFG, '');
$bk = @file_get_contents(SCG_BACKUP);
scg_cfg_set(SCG_CFG, '');
@unlink(SCG_BACKUP);
$n = scg_load_settings();
check($n['mode'] === 'gateway' && ($n['gw']['GW_VPN']['follow'] ?? '') === 'GRP_FAILOVER', 'new install: queues per gateway, VPN preset');
scg_cfg_set(SCG_CFG, $savedset);
if ($bk !== false) { file_put_contents(SCG_BACKUP, $bk); }

if ($savedgw === null) { unset($config['gateways']); } else { $config['gateways'] = $savedgw; }
if ($savedovpn === null) { unset($config['openvpn']); } else { $config['openvpn'] = $savedovpn; }
