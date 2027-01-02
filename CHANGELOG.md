# Changelog

## 0.7.29
- **New queue numbers are reported** (#54): pfSense numbers limiter queues in
  config order, so adding an interface gives the queues behind it new numbers.
  Existing connections keep their old number and can end up in a different
  queue (for example downloads in a backup WAN's upload queue). *Generate /
  Update* now counts these queues and offers a **Reset states** button.

## 0.7.28
- **UPnP / PCP mappings recognized** (#53): connections through ports that
  programs open via pfSense's UPnP IGD & PCP service skip all filter rules.
  Limiter Live now lists them as *UPnP/PCP mapping, not shaped* (with a link to
  the UPnP status page) instead of a port forward with "Pass", and the Class
  Generator warns when the service is on (deny a host in the UPnP ACL to keep
  it shaped).

## 0.7.27
- **CoDel is repaired automatically** (#52): when pfSense reloads the limiters
  under load (e.g. filter reloads during gateway events), busy queues lose
  CoDel (`config_aqm … flowset busy`). The Autorate service checks every 30 s
  and re-creates the affected limiters (at most every 10 min, gives up after 3
  attempts that do not help). Option *Repair CoDel automatically* on the
  Autorate page, on by default.

## 0.7.26
- **"Not shaped" split into its parts** (#18): Limiter Live shows how much
  traffic of each shaped interface did not pass its queues (with a hint to
  reset its states), plus port forwards, VPN tunnel overhead, pfSense itself
  and the rest, measured over the same window as the queue counters.

## 0.7.25
- **Rejected firewall rules are reported** (#50): if pf rejects the ruleset
  (pfSense keeps the previous rules), *Generate / Update* shows pfSense's error
  instead of success, and the Class Generator and Limiter Live show a red box
  until a later reload succeeds. Also covers rejections caused by other rules.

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

## Earlier versions

Versions before 0.7.22 are in the git history (`git log`).
