<?php
/* IPv4 address of a real interface: from $GLOBALS['FAKE_IFADDR'] (real => address), else '' */
function find_interface_ip($real, $flush = false) { return $GLOBALS['FAKE_IFADDR'][$real] ?? ''; }
