<?php
/* Limiter names (scg_dn_names) are cached until config.xml or the limiter rules change (issue #16) */
require __DIR__ . '/_boot.php';
@unlink(SCG_DN_NAMES_CACHE);
@unlink(SCG_DN_RULES);
$a = scg_dn_names();
check(is_array($a) && count($a) == 3 && $a[0] && is_int(array_key_first($a[0])), 'names computed, pipe numbers are integers (' . count($a[0]) . ' limiters)');
check(is_file(SCG_DN_NAMES_CACHE), 'cache file written');
/* Marker in the cache: an unchanged key returns the cached content */
$j = json_decode(file_get_contents(SCG_DN_NAMES_CACHE), true);
$first = array_key_first($j['names'][0]);
$j['names'][0][$first]['name'] = 'CACHED';
file_put_contents(SCG_DN_NAMES_CACHE, json_encode($j));
check(scg_dn_names()[0][$first]['name'] === 'CACHED', 'unchanged key: cache used');
/* Limiter rules reloaded (new file time): recomputed */
file_put_contents(SCG_DN_RULES, "pipe 1 config bw 1Mb\n");
touch(SCG_DN_RULES, time() + 5);
check(scg_dn_names(true)[0][$first]['name'] === 'CACHED', 'stale allowed (gateway process): old cache returned, no recomputing');
check(scg_dn_names()[0][$first]['name'] !== 'CACHED', 'key changed: recomputed');
check(scg_dn_names()[0] == $a[0] && scg_dn_names()[1] == $a[1] && scg_dn_names()[2] == $a[2], 'cached result equals the computed one');
@unlink(SCG_DN_RULES);
@unlink(SCG_DN_NAMES_CACHE);
