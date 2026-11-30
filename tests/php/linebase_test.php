<?php
/* Latency baselines per line: a slower backup line must not inherit the base latency of the main line */
require __DIR__ . '/_boot.php';
global $config;
$config['gateways'] = array(
	'gateway_item' => array(
		array('name' => 'GW_WAN', 'interface' => 'wan', 'ipprotocol' => 'inet', 'defaultgw' => true),
		array('name' => 'GW_LTE', 'interface' => 'opt2', 'ipprotocol' => 'inet'),
	),
);
$GLOBALS['FAKE_GWSTATUS'] = array('GW_WAN' => 'online', 'GW_LTE' => 'online');
/* Autorate maximum = limiter bandwidth: backup limiters 40/20 Mbit/s */
$__bk = array($config['dnshaper']['queue'][0]['bandwidth'] ?? null, $config['dnshaper']['queue'][1]['bandwidth'] ?? null);
$config['dnshaper']['queue'][0]['bandwidth']['item'][0] = array('bw' => '40', 'bwscale' => 'Mb');
$config['dnshaper']['queue'][1]['bandwidth']['item'][0] = array('bw' => '20', 'bwscale' => 'Mb');
$s = scg_load_settings();
$s['mode'] = 'gateway';
$s['gw'] = array('GW_WAN' => array('down' => 'LimDown', 'up' => 'LimUp', 'cap' => false, 'follow' => ''),
	'GW_LTE' => array('down' => 'Backup_Down', 'up' => 'Backup_Up', 'cap' => false, 'follow' => ''));
$cfg = scg_ar_settings();
$cfg['enable'] = true;
$cfg['learnbase'] = true;
$cfg['reflectors'] = '192.0.2.1';
$cfg['down'] = array('pipe' => 'LimDown', 'min' => '80', 'base' => '800', 'max' => '800');
$cfg['up'] = array('pipe' => 'LimUp', 'min' => '1.5', 'base' => '22', 'max' => '45');
$cfg['gw'] = array('GW_LTE' => array('enable' => '1', 'down' => array('min' => 1, 'base' => 6, 'max' => 40), 'up' => array('min' => 0.4, 'base' => 2, 'max' => 20)));
$pr = scg_ar_gw_profiles($cfg, $s);
$gws = scg_gateways();

/* Old memory file (no baselines per line): its baselines count for the first line, learned base per gateway is dropped once */
$ar = new SCGAutorate($cfg, array('refl' => array('192.0.2.1' => 15.0), 'learned_gw' => array('GW_LTE' => array('down' => 1000, 'up' => 400))), true);
$ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 100.0);
check($ar->refl['192.0.2.1']['baseline'] == 15.0 && $ar->lineKey() === 'gw:GW_WAN', 'old file: saved base latency used for the first gateway');
$ar->setGateway('GW_LTE', $pr['GW_LTE'], $gws['GW_LTE'], 200.0);
check($ar->refl['192.0.2.1']['baseline'] === null, 'other gateway: base latency learned fresh, not the one of the main line');
check($ar->dirs['down']['shaper'] == 6000 && $ar->dirs['up']['shaper'] == 2000, 'old file: learned base per gateway dropped, start from the base values');
$ar->onRtt('192.0.2.1', 48.0, 201.0);
check($ar->refl['192.0.2.1']['baseline'] == 48.0 && $ar->refl['192.0.2.1']['delta'] == 0.0, 'LTE: first sample sets its own base latency, no congestion');
$ar->onRtt('192.0.2.1', 50.0, 201.5);
check($ar->refl['192.0.2.1']['delta'] < 30, 'LTE: normal LTE latency is not congestion');

/* Back to the main line: its base latency returns */
$ar->setGateway('GW_WAN', $pr['GW_WAN'], $gws['GW_WAN'], 300.0);
check($ar->refl['192.0.2.1']['baseline'] == 15.0, 'back on GW_WAN: its base latency again');
$mem = $ar->memory();
check(isset($mem['refl_line']['gw:GW_WAN']['refl']['192.0.2.1'], $mem['refl_line']['gw:GW_LTE']['refl']['192.0.2.1'])
	&& $mem['refl_line']['gw:GW_LTE']['refl']['192.0.2.1'] < 49 && $mem['refl_line']['gw:GW_WAN']['refl']['192.0.2.1'] == 15.0,
	'memory keeps the base latency of each line');

/* Restart with the new file while LTE is active: LTE base latency, learned base kept */
$mem['learned_gw'] = array('GW_LTE' => array('down' => 9000, 'up' => 1500));
$ar = new SCGAutorate($cfg, json_decode(json_encode($mem), true), true);
$ar->setGateway('GW_LTE', $pr['GW_LTE'], $gws['GW_LTE'], 400.0);
check($ar->refl['192.0.2.1']['baseline'] < 49 && $ar->refl['192.0.2.1']['baseline'] > 47 && $ar->dirs['down']['shaper'] == 9000,
	'restart on LTE: its base latency and learned base');

/* Single mode with failover: own base latency on the backup line */
$c1 = $cfg;
$c1['bk'] = array('down' => array('min' => 1, 'base' => 6, 'max' => 40), 'up' => array('min' => 0.4, 'base' => 2, 'max' => 20));
$ar = new SCGAutorate($c1, array('refl' => array('192.0.2.1' => 15.0)));
check($ar->refl['192.0.2.1']['baseline'] == 15.0 && $ar->lineKey() === 'main', 'single mode: main line keeps the saved base latency');
$ar->setFailover('igb2', 'LTE', 100.0);
check($ar->refl['192.0.2.1']['baseline'] === null, 'failover: backup line learns its own base latency');
$ar->onRtt('192.0.2.1', 45.0, 101.0);
$ar->setFailover(null, '', 200.0);
check($ar->refl['192.0.2.1']['baseline'] == 15.0, 'back on the main line: main base latency');
$ar->setFailover('igb2', 'LTE', 300.0);
check($ar->refl['192.0.2.1']['baseline'] == 45.0, 'next failover: backup base latency remembered');

unset($config['gateways'], $GLOBALS['FAKE_GWSTATUS']);
foreach (array(0, 1) as $__i) {
	if ($__bk[$__i] === null) {
		unset($config['dnshaper']['queue'][$__i]['bandwidth']);
	} else {
		$config['dnshaper']['queue'][$__i]['bandwidth'] = $__bk[$__i];
	}
}
