# Changelog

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

## 0.7.18
- **Follow refresh skips deleted gateways and interfaces** (issue #35): when
  the Autorate service rewrites gateway rules after a group failover, only
  gateways and interfaces that exist right now get rules. Settings of deleted
  ones are skipped, dropped from the follow file, logged once per refresh and
  still reported as orphaned in the Class Generator; never created again.

## 0.7.17
- **Orphaned objects** (issue #35): generated rules, queues and settings
  entries of interfaces or gateways deleted in pfSense are detected. The
  Class Generator shows a panel *Orphaned objects* (names and counts) with
  *Remove orphaned objects*: drops the settings entries and updates the
  generated objects with the saved settings; queue numbers and tracker IDs
  of unchanged rules stay. The plan never builds rules for interfaces that no
  longer exist (also not when gateway rules follow a group).

## Earlier versions

Versions before 0.7.17 are in the git history (`git log`).
