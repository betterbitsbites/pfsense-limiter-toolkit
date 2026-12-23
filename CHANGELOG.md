# Changelog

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

## 0.7.19
- **Security review fixes:**
  - Re-creating limiters writes its dnctl files with random names in the
    root-only `/var/run` instead of fixed names in `/tmp` (a symlink there
    could have made root overwrite another file).
  - The speed test upload file moved from the world-writable `/var/tmp` to
    `/var/db`; a symlink in its place is removed.
  - Limiter Live: killing connections, resetting states, the expire fix and
    re-creating limiters also need the Class Generator privilege; the Limiter
    Live privilege alone only shows.
  - The ASN list URL must use `https://` and contain no `%` besides the one
    `%s` (inserted with `str_replace`, an extra `%d` no longer breaks
    "Generate").
  - Release workflow: actions pinned by commit, checkout keeps no token.

## Earlier versions

Versions before 0.7.19 are in the git history (`git log`).
