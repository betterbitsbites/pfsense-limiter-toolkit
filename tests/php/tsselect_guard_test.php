<?php
/* Issue #22: reflector selection not during congestion; country fallback when the lookup fails */
require __DIR__ . '/_boot.php';

/* congested(): congestion window or a cut in the last 2 minutes */
$ar = new SCGAutorate(scg_ar_settings(), array(), false);
check(!$ar->congested(1000.0), 'fresh controller: not congested');
$ar->bloat = true;
check($ar->congested(1000.0), 'congestion window: congested');
$ar->bloat = false;
$ar->cuts = array(array('t' => 950.0, 'dir' => 'up', 'from' => 5000, 'to' => 4500, 'why' => 'owd'));
check($ar->congested(1000.0), 'cut 50 s ago: congested');
check(!$ar->congested(1100.0), 'last cut over 2 min ago: not congested');

/* scg_ts_known_country(): own selection first, then the shared one, then other gateways */
$own = scg_ts_sel_path('GW_A');
$other = scg_ts_sel_path('GW_B');
$bak = array();
foreach (array($own, $other, SCG_AR_TS_SEL) as $f) {
	$bak[$f] = file_exists($f) ? file_get_contents($f) : null;
	@unlink($f);
}
check(scg_ts_known_country('GW_A') === '', 'no selection anywhere: no country');
file_put_contents($other, json_encode(array('country' => 'NL')));
check(scg_ts_known_country('GW_A') === 'NL', 'country of another gateway used');
file_put_contents($own, json_encode(array('country' => '')));
check(scg_ts_known_country('GW_A') === 'NL', 'own selection without country skipped');
file_put_contents($own, json_encode(array('country' => 'de')));
check(scg_ts_known_country('GW_A') === 'DE', 'own selection preferred');
foreach ($bak as $f => $c) {
	if ($c === null) {
		@unlink($f);
	} else {
		file_put_contents($f, $c);
	}
}

/* One selection lock per gateway: a running selection for GW_A does not block GW_B */
$la = scg_ar_gw_path(SCG_AR_TS_LOCK, 'GW_A');
file_put_contents($la, (string)getmypid());
check(scg_ts_select_running('GW_A') && !scg_ts_select_running('GW_B') && !scg_ts_select_running(), 'lock of GW_A only blocks GW_A');
@unlink($la);
check(!scg_ts_select_running('GW_A'), 'lock removed: GW_A free again');
