<?php
/* Limiter Live interface counters: a VLAN parent does not count its VLANs again */
require __DIR__ . '/_boot.php';
global $config;
$find = function ($list, $if) { foreach ($list as $e) { if ($e['if'] === $if) return $e; } return null; };
$a = scg_if_counters();
$lan0 = $find($a, 'lan');
$config['vlans']['vlan'] = array(
	array('if' => 'igb1', 'tag' => '10', 'vlanif' => 'igb1.10'),
	array('if' => 'igb1', 'tag' => '20', 'vlanif' => 'igb1.20'),
	array('if' => 'igb1', 'tag' => '30', 'vlanif' => 'igb1.30'),
);
$b = scg_if_counters();
$lan = $find($b, 'lan');
$v10 = $find($b, 'opt1');
$x10 = scg_if_bytes('igb1.10'); $x20 = scg_if_bytes('igb1.20'); $x30 = scg_if_bytes('igb1.30');
$exp = $lan0['out'] - $x10['out'] - $x20['out'] - $x30['out'];
check($lan !== null && abs($lan['out'] - $exp) < $lan0['out'] * 0.01, 'parent igb1: counters of its VLANs subtracted');
check($v10 !== null && abs($v10['out'] - $x10['out']) < $x10['out'] * 0.01, 'VLAN igb1.10 itself unchanged');
check($find($b, 'wan')['out'] > 0, 'other interfaces unchanged');
$config['vlans']['vlan'] = array(array('if' => 'igb0', 'tag' => '99', 'vlanif' => 'igb9.99'));
check($find(scg_if_counters(), 'wan')['out'] > 0, 'unknown VLAN interface: nothing subtracted, no error');
unset($config['vlans']);
