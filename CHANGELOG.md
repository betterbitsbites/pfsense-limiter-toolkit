# Changelog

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

## 0.7.16
- **New gateways start not shaped** (issue #34). Gateways missing from the
  settings (e.g. a newly added VPN tunnel) no longer get the recommended
  setting automatically, so unused tunnels are not shaped by accident. A fresh
  install gives limiters only to the WAN of the default route. The
  recommendation stays visible below each VPN gateway; for a gateway that is
  not shaped it is plain info, yellow only when a shaped gateway differs.

## 0.7.15
- **Templates for games, applications and peer-to-peer** (issue #33): add
  entries yourself without a package update. Class Generator > *Templates*:
  import one or several JSON files (`shaperclassgen-template/1`: kind, id,
  label, role, ports, optional AS numbers for games), list, export and remove
  them; *Export all* writes the built-in entries as templates. Same id: only
  replaced with *Replace templates with the same id*. Strict checks (format,
  ports, roles, no built-in ids, 64 KB per file). Imported games/P2P are
  selected right away, apps get the class of their role. Stored in the
  package settings. Examples and format: `templates/` (Fortnite, Mumble).

## Earlier versions

Versions before 0.7.15 are in the git history (`git log`).
