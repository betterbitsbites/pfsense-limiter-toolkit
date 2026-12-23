<?php
/* Issue #26: what a quiet line returns to (learned base slowly, base quickly, limiter bandwidth quickly) */
require __DIR__ . '/_boot.php';
global $config;
$q0 = $config['dnshaper']['queue'][0];
$lname = $q0['name'];
$bk = $q0['bandwidth'] ?? null;
$config['dnshaper']['queue'][0]['bandwidth']['item'][0] = array('bw' => '600', 'bwscale' => 'Mb');

check(scg_ar_idlemode(array('learnbase' => true)) === 'learned', 'old settings, learned base on -> learned');
check(scg_ar_idlemode(array('learnbase' => false)) === 'base', 'old settings, learned base off -> base, quickly');
check(scg_ar_idlemode(array('learnbase' => false, 'idlemode' => 'limiter')) === 'limiter', 'limiter mode kept');
check(scg_ar_idlemode(array('learnbase' => false, 'idlemode' => 'learned')) === 'base', 'learned without learnbase -> base');

function im_mk($mode, $lname) {
	$cfg = scg_ar_settings();
	$cfg['enable'] = true;
	$cfg['reflectors'] = '192.0.2.1';
	$cfg['idlemode'] = $mode;
	$cfg['learnbase'] = ($mode === 'learned');
	$cfg['down'] = array('pipe' => $lname, 'min' => 80, 'base' => 500, 'max' => 800);
	$cfg['up'] = array('pipe' => '', 'min' => '', 'base' => '', 'max' => '');
	$ar = new SCGAutorate($cfg, array('learned' => array('down' => array('pipe' => $lname, 'kbit' => 200000))));
	$ar->resolve(array(3 => array('name' => $lname)));
	$ar->dirs['down']['shaper'] = 200000;
	return $ar;
}
function im_run($ar, $secs) {
	for ($t = 1000.0; $t < 1000.0 + $secs; $t += 0.5) {
		$ar->onRtt('192.0.2.1', 20, $t);
		$ar->tick($t, array(3 => array('bw' => 1, 'bytes' => 0)), array('down' => 0, 'up' => 0));
	}
	return $ar->dirs['down']['shaper'];
}
$s = im_run(im_mk('learned', $lname), 10);
check($s < 210000, sprintf('learned: stays at the learned base 200 (%.0f kbit/s after 10 s)', $s));
$s = im_run(im_mk('base', $lname), 10);
check($s > 490000 && $s <= 500000, sprintf('base, quickly: at the base 500 within 10 s (%.0f)', $s));
$ar = im_mk('limiter', $lname);
$s = im_run($ar, 10);
check($s > 590000 && $s <= 600000, sprintf('limiter, quickly: at the limiter bandwidth 600 within 10 s (%.0f)', $s));
$st = $ar->status('socket')['dirs']['down'];
check($st['idlemode'] === 'limiter' && $st['target'] == 600000, 'status: mode and target');
$config['dnshaper']['queue'][0]['bandwidth']['item'][0] = array('bw' => '2', 'bwscale' => 'Gb');
$s = im_run(im_mk('limiter', $lname), 10);
check($s <= 800000 && $s > 790000, 'limiter above the maximum: capped at the maximum');

if ($bk === null) { unset($config['dnshaper']['queue'][0]['bandwidth']); } else { $config['dnshaper']['queue'][0]['bandwidth'] = $bk; }
