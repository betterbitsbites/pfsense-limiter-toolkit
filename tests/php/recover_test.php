<?php
/* Issue #25: learned base returns to the base while the line is quiet */
require __DIR__ . '/_boot.php';
$cfg = scg_ar_settings();
$cfg['enable'] = true;
$cfg['learnbase'] = true;
$cfg['reflectors'] = '192.0.2.1';
$cfg['up'] = array('pipe' => 'LimUp', 'min' => 1.5, 'base' => 22, 'max' => 45);
$cfg['down'] = array('pipe' => 'LimDown', 'min' => 80, 'base' => 800, 'max' => 800);
$ar = new SCGAutorate($cfg, array('learned' => array('down' => array('pipe' => 'LimDown', 'kbit' => 260000), 'up' => array('pipe' => 'LimUp', 'kbit' => 1660))));
$ar->resolve(array(3 => array('name' => 'LimDown'), 4 => array('name' => 'LimUp')));
$pipes = array(3 => array('bw' => 1, 'bytes' => 0), 4 => array('bw' => 1, 'bytes' => 0));
function rc_run($ar, $pipes, $from, $to) {
	for ($t = $from; $t < $to; $t += 0.5) {
		$ar->tick($t, $pipes, array('down' => 0, 'up' => 0));
	}
}
$t0 = 1000.0;
check($ar->dirs['down']['learned'] == 260000 && $ar->dirs['up']['learned'] == 1660, 'start: learned base 260 / 1.66 Mbit/s');
rc_run($ar, $pipes, $t0, $t0 + 290);
check($ar->dirs['down']['learned'] == 260000 && !$ar->dirs['down']['recovering'], 'quiet < 5 min: learned base unchanged');
rc_run($ar, $pipes, $t0 + 290, $t0 + 900);
$d = $ar->dirs['down']['learned'];
check($d > 550000 && $d < 650000 && $ar->dirs['down']['recovering'], sprintf('10 min after the 5 min: ~63 %% of the way (%.0f kbit/s)', $d));
check($ar->status('socket')['dirs']['down']['recovering'] === true, 'status shows recovering');
check($ar->dirs['up']['learned'] > 13000 && $ar->dirs['up']['learned'] <= 22000, 'upload returns towards its base 22, not the maximum 45');
rc_run($ar, $pipes, $t0 + 900, $t0 + 2700);
check($ar->dirs['down']['learned'] > 0.97 * 800000, 'after 45 min: > 97 % of the base');
check(abs($ar->dirs['down']['shaper'] - $ar->dirs['down']['learned']) < 0.02 * 800000, 'idle limit follows the learned base');
rc_run($ar, $pipes, $t0 + 2700, $t0 + 3900);
check($ar->dirs['down']['learned'] == 800000 && !$ar->dirs['down']['recovering'], 'after 65 min: exactly at the base, recovery done');
/* a cut stops the recovery for 5 min */
$ar->dirs['down']['learned'] = 300000;
$ar->dirs['down']['lastDec'] = $t0 + 3900;
rc_run($ar, $pipes, $t0 + 3900, $t0 + 4150);
check($ar->dirs['down']['learned'] == 300000, 'no recovery within 5 min after a cut');

/* Issue #42: short spikes at low load pause the recovery but do not restart the 5 min */
$ar->dirs['down']['learned'] = 300000;
$ar->dirs['down']['lastDec'] = $t0 + 5000;
$ar->dirs['down']['busyAt'] = -1e9;
for ($t = $t0 + 5000; $t < $t0 + 5600; $t += 0.5) {
	$spike = fmod($t - $t0, 120.0) < 1.0;   /* 1 s spike every 2 min, no load */
	$ar->tick($t, $pipes, array('down' => 0, 'up' => 0));
	if ($spike) {
		$ar->bloat = true;
	}
}
$ar->bloat = false;
check($ar->dirs['down']['learned'] > 300000, sprintf('spikes every 2 min at no load: recovery runs 5 min after the cut (%.0f kbit/s)', $ar->dirs['down']['learned']));
/* congestion under load restarts the wait */
$ar->dirs['down']['learned'] = 300000;
$ar->dirs['down']['busyAt'] = $t0 + 5600;
rc_run($ar, $pipes, $t0 + 5600, $t0 + 5850);
check($ar->dirs['down']['learned'] == 300000, 'congestion under load: no recovery for 5 min');
rc_run($ar, $pipes, $t0 + 5850, $t0 + 6000);
check($ar->dirs['down']['learned'] > 300000, 'recovery starts 5 min after the congestion under load');
