<?php
/* Aliases created by Generate must be known to the in-process filter reload (issue #36) */
require __DIR__ . '/_boot.php';
$GLOBALS['ev'] = array();
if (true) {
	function alias_make_table() { $GLOBALS['ev'][] = 'table'; }
	function filter_configure_sync() { $GLOBALS['ev'][] = 'sync'; }
}
scg_filter_reload_sync();
check($GLOBALS['ev'] === array('table', 'sync'), 'alias table rebuilt before the synchronous filter reload');
$src = file_get_contents(__DIR__ . '/../../files/usr/local/pkg/shaperclassgen.inc');
check(substr_count($src, 'filter_configure_sync();') === 1, 'apply and follow refresh reload only through scg_filter_reload_sync()');
check(substr_count($src, 'scg_filter_reload_sync();') >= 2, 'apply and follow refresh call scg_filter_reload_sync()');
$GLOBALS['ev'] = array();
if (true) {
	function config_read_file($parse = false, $restore = true) { return true; }
}
check(scg_cfg_reload() && $GLOBALS['ev'] === array('table'), 'service config re-read also rebuilds the alias table');
