<?php
/* Templates: parse, validate, import, rules, export, remove (issue #33) */
require __DIR__ . '/_boot.php';
$root = dirname(__DIR__, 2);
$e = array();
$fn = scg_tpl_parse(file_get_contents("$root/templates/fortnite.json"), 'fortnite.json', $e);
check(!$e && count($fn) == 1 && $fn[0]['id'] === 'fortnite' && count($fn[0]['entries']) == 5, 'example fortnite.json parses');
$mu = scg_tpl_parse(file_get_contents("$root/templates/mumble.json"), 'mumble.json', $e);
check(!$e && $mu[0]['kind'] === 'app' && $mu[0]['role'] === 'voip', 'example mumble.json parses');

$bad = array(
	'{"format":"x"}' => 'unknown format',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"steam","label":"S","entries":[{"proto":"udp","ports":"1"}]}' => 'built-in',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"g","label":"G","entries":[{"proto":"udp","ports":"70000"}]}' => 'entry 1',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"g","label":"G","entries":[{"proto":"icmp","ports":"1"}]}' => 'entry 1',
	'{"format":"shaperclassgen-template/1","kind":"app","id":"g","label":"G","asns":[1],"entries":[{"proto":"udp","ports":"1"}]}' => 'only allowed for games',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"G!","label":"G","entries":[{"proto":"udp","ports":"1"}]}' => 'id must',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"g","label":"<b>","entries":[{"proto":"udp","ports":"1"}]}' => 'label',
	'{"format":"shaperclassgen-template/1","kind":"game","id":"g","label":"G","role":"vip","entries":[{"proto":"udp","ports":"1"}]}' => 'role',
	'not json' => 'not valid JSON',
);
foreach ($bad as $txt => $why) {
	$e = array();
	$r = scg_tpl_parse($txt, 'f.json', $e);
	check(!$r && $e && strpos($e[0], $why) !== false, "rejected: {$why} (" . ($e[0] ?? '') . ')');
}
$e = array();
check(!scg_tpl_parse(str_repeat(' ', SCG_TPL_MAXSIZE + 1), 'big.json', $e) && strpos($e[0], 'too large') !== false, 'rejected: file too large');
$e = array();
$two = scg_tpl_parse(json_encode(array($fn[0], $mu[0])), 'list.json', $e);
check(!$e && count($two) == 2, 'a file may hold a list of templates');

$s = scg_default_settings('simple');
$s['vlans'] = array(array('if' => 'lan', 'enable' => true, 'tag' => 'LAN', 'factor' => 1, 'down' => 'LimDown', 'up' => 'LimUp'));
$s['games'] = array();
$msgs = array(); $err = array();
$s = scg_tpl_import($s, $two, false, $msgs, $err);
check(!$err && in_array('fortnite', $s['games'], true) && $s['others']['mumble'] === 'qRealtime', 'import: game selected, app gets the class of its role');
check(isset(scg_games_all($s)['fortnite']) && isset(scg_others_all($s)['mumble']), 'imported entries appear in the lists');
$p = scg_build_plan($s);
$ports = array();
foreach ($p['rules'] as $r) {
	$v = (string)($r['destination']['port'] ?? '');
	$ports = array_merge($ports, isset($p['aliases'][$v]) ? explode(' ', $p['aliases'][$v]['address']) : array($v));
}
check(in_array('12000:65000', $ports, true) && in_array('64738', array_map(function ($x) { return str_replace(':', '-', $x); }, $ports), true), 'rules contain the template ports');
$err = array();
$s2 = scg_tpl_import($s, array($fn[0]), false, $msgs, $err);
check(count($err) == 1 && strpos($err[0], 'already imported') !== false, 'same id without replace: refused');
$f2 = $fn[0]; $f2['label'] = 'Fortnite new';
$err = array();
$s2 = scg_tpl_import($s, array($f2), true, $msgs, $err);
check(!$err && $s2['templates']['fortnite']['label'] === 'Fortnite new', 'same id with replace: updated');

/* stored and loaded again: app class kept */
$s['others']['mumble'] = 'qInteractive';
scg_store_settings($s);
$l = scg_load_settings();
check(($l['others']['mumble'] ?? '') === 'qInteractive' && isset($l['templates']['fortnite']), 'settings keep templates and the app class');

/* game template with AS numbers */
$g = scg_tpl_parse('{"format":"shaperclassgen-template/1","kind":"game","id":"pubgame","label":"Pub Game","asns":["AS64501"],"entries":[{"proto":"udp","ports":"7777"}]}', 'p.json', $e);
$s = scg_tpl_import($s, $g, false, $msgs, $err);
check(isset(scg_gamenet_asns($s)[64501]) && isset(scg_build_plan($s)['aliases']['SCG_AS64501']), 'template AS numbers become game network aliases');

/* export */
$all = scg_tpl_export($s, 'all');
$ok = count($all) > 20;
foreach ($all as $t) {
	$x = $t; $x['id'] = preg_replace('/-copy$/', '-x', $x['id']);
	$ok = $ok && scg_tpl_check(array_merge($x, array('id' => substr('x' . md5($x['id']), 0, 20))), $why) !== null;
}
check($ok, 'export all: built-ins and imported, all valid templates');
check(scg_tpl_export($s, 'fortnite') === $s['templates']['fortnite'], 'export one');

/* remove */
$s = scg_tpl_remove($s, 'fortnite');
$s = scg_tpl_remove($s, 'mumble');
check(!isset($s['templates']['fortnite']) && !in_array('fortnite', $s['games'], true) && !isset($s['others']['mumble']), 'remove: template, selection and class gone');
scg_store_settings(scg_default_settings('simple'));
