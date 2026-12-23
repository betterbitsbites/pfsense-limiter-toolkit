# Changelog

## 0.7.24
Found by lab tests (dual WAN, VPN, damaged files, edge cases):
- **Real-time device / low-priority address** (#46): rules with a fixed IPv4
  address were also generated for IPv6; pf rejected the whole ruleset and kept
  the old one. The IP version now follows the address.
- **Autorate without ping answers** (#47): no longer raises limits to the
  maximum or learns them; state "no ping answers", log line, label in Limiter
  Live.
- **Queue length** limited to 1–10000 (#48); larger values overflowed in
  dummynet.
- Robustness (#49): damaged history or speed test lines no longer break the
  graphs; the speed test upload file is removed after each test and on
  uninstall; Autorate page counts processes and controlling ones; Limiter Live
  hides reset/kill buttons without the Class Generator privilege; priority
  factor at least 0.01; messages name interfaces by description; English
  pinger errors.

## 0.7.23
- **English config history** (issue #45): the package wrote some config
  change descriptions in German (generate, remove, gateway rules following a
  group member); they are English now. Tested in a lab with dual WAN, a
  gateway group and an OpenVPN client following the group (failover and
  return, parallel gateways, latency per gateway, VPN state reset, limited
  data volume).

## 0.7.22
- **Port forwards in Limiter Live** (issue #40): on pfSense 2.9 the WAN state
  of a port forward has the interface `all`; it is now matched to the WAN, so
  unshaped port forwards are listed again. Port forwards with *Filter rule
  association: Pass* skip all filter rules and are never shaped: they are
  always listed and marked, and the Class Generator names them.
- **Queue length** (issue #41): empty now means 1000 packets for CoDel
  classes (pfSense's 50 made the class weights hardly work at high
  bandwidth); Tail Drop classes keep 50. Own values stay.
- **Learned base recovery** (issue #42): short latency spikes of an idle line
  no longer restart the 5-minute wait; it counts from the last cut or
  congestion under load.
- **Small fixes** (issue #43): no csrf-magic JS error in Limiter Live,
  clearer orphan message, English console texts of the service and installer.

## 0.7.21
- **Limiter Live, bypass list without pfSense's own pings** (issue #37): ICMP
  states of pfSense itself (Autorate, latency probes, gateway monitoring) are
  no longer listed as connections that may bypass the limiters.
- **Limiter Live, VLAN parent** (issue #38): the counters of the VLANs are
  subtracted from their parent interface, which no longer shows the VLAN
  traffic a second time.
- **pfSense 2.9.2** (issue #39): ready-made package; install with `fetch` and
  `pkg-static add` of the local file (on 2.9.2 `pkg-static add` cannot verify
  GitHub's download server).

## 0.7.20
- **Generate / Update no longer skips rules of new aliases** (issue #36):
  when the generated aliases did not exist yet (first run, after Remove or a
  reinstall), the firewall reload in the same request did not know them and
  skipped their rules ("Unresolvable destination alias"). The package now
  rebuilds pfSense's alias table before its own reloads and when the Autorate
  service re-reads the config.

## Earlier versions

Versions before 0.7.20 are in the git history (`git log`).
