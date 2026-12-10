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

## 0.7.14
- **Far fewer generated rules** (issue #32). On a setup with 10 interfaces
  and 6 gateways, 770 floating rules were generated; every filter reload has
  to load them all.
  - Interface rules: the ports of a class are collected in port aliases
    (`SCG_P_<class>_TCP/_UDP/_TU`, `_SRC` for source ports, `SCG_P_NOQUIC` =
    UDP except 443), one rule per class and protocol instead of one per
    app, protocol and port range (about 35 → 12–16 rules per interface with
    all games enabled). Device and AS-network rules need one rule instead
    of two.
  - *Queues per gateway*: gateways that use the same limiter pair (a WAN and
    the VPN tunnels following it) share one rule on all their interfaces
    for gateway, inbound and latency-probe rules. When a tunnel switches
    pair, the follow refresh rewrites the gateway rules.
  - Generated aliases (`SCG_LOCALNETS`, game networks, game servers, port
    aliases) say *do not delete, used by ShaperClassGen rules* in their
    description.
  - The interface rules get new tracker IDs once (rule switches set up per
    app, e.g. in Home Assistant, have to be set up again).

## 0.7.13
- *Queues per gateway* is no longer marked *test* and is the default for new
  installs (issue #31); the default gateway and VPN gateways are preset
  (limiters still have to be chosen). Existing settings keep their mode.

## 0.7.12
- Class Generator, *Limiters per gateway* (issue #30): OpenVPN **server**
  tunnels (e.g. remote access) are often left unshaped on purpose. Their hint
  is now information only (which WAN the tunnel runs over, which limiters
  would shape it), without the "current setting differs" warning, and new
  server gateways start as *not shaped*.

## 0.7.11
- Class Generator, *Limiters per gateway* (issue #29): VPN gateways get the
  setting that fits their tunnel. OpenVPN client with a gateway group as
  interface → follow the group; bound to one WAN → that WAN's limiters;
  interface *any* and WireGuard → follow the default gateway of pfSense.
  Preselected on the first switch to the mode and for new VPN gateways; a hint
  below each VPN gateway shows the detected tunnel, the recommendation and
  whether the current setting differs (with a warning for OpenVPN on *any*:
  slow reconnect after a failover). README section *VPN tunnels: which
  setting?*.

## 0.7.10
- Class Generator, *Limiters per gateway*: a VPN gateway can also **follow the
  default gateway of pfSense** (System > Routing), not only a gateway group –
  for tunnels that are not bound to a group, e.g. WireGuard, whose packets
  take the default route. A group as default gateway → its active member; a
  single gateway → that one; automatic or down → the gateway of the current
  default route. The rules follow a change like with a group. The option
  group in the list is now called *Follow the WAN of the tunnel*.

## 0.7.9
- **Connections started from the internet are shaped** (issue #19). A port
  forward (or any connection from the internet to a host in a shaped
  interface) entered on the WAN and went straight to the host, bypassing the
  interface rules in both directions. New option *Shape connections started
  from the internet (port forwards)* (default on): one floating match rule per
  interface on the interfaces with a gateway, direction in, destination = the
  interface's network, into the qDefault queues of the interface (In pipe =
  download, Out pipe = upload). Mode *Queues per gateway*: one rule per gateway
  and interface with that gateway's queues; VPN gateways that follow a group
  switch them along. Existing port-forward connections need a state reset.
- Limiter Live, *Connections that may bypass the limiters*: port forwards to
  shaped interfaces are no longer listed once the inbound rules were applied
  before the connection started.

## 0.7.8
- Autorate page: the first option of *When the line is quiet, return to* is
  now called *Learned base, which slowly returns to the base* (the limit goes
  back to the learned base, the learned base slowly to the base; issue #26).

## 0.7.7
- Autorate page: **When the line is quiet, return to** (issue #26) replaces
  the checkbox "Learn base automatically": *Learned base, slowly back to the
  base* (as in 0.7.6, default), *Base, quickly* (like cake-autorate: about
  20 % of the gap per tick, a few seconds) or *Limiter bandwidth, quickly*
  (the limiter's configured bandwidth, within minimum and maximum). Old
  settings: learned base on → first option, off → *Base, quickly*. Limiter
  Live shows the target.
- The package version is shown below the tabs on every page of the package
  (issue #27).

## 0.7.6
- Autorate: the learned base returns to the base while the line is quiet
  (issue #25). After 5 min with little load (< 50 %), no congestion and no
  cut, a learned base below the configured base climbs back to it (time
  constant 10 min, about 95 % after 30 min; the base, not the maximum, so a
  cautious upload start value stays). A cut lowers it at once, as before.
  Before, a learned base lowered by an evening congestion stayed low on a free
  line until a transfer loaded that direction to 75 %. Shown as "recovering"
  on the Autorate page and in Limiter Live.

## 0.7.5
- Latency per interface per gateway (issue #24), mode "Queues per gateway":
  every gateway's Autorate process sends the probes from its own address,
  through its own queues, against its own reference (before, only the
  gateway with the default route measured, so interfaces leaving through
  another gateway were measured through the wrong queues). The gateway with
  the default route measures all interfaces; the others only interfaces with
  traffic through their queues in the last 5 minutes (`dnctl queue show`
  every 10 s, more than 15 KB/s). Limiter Live shows one section per gateway
  with its own reference row.

## 0.7.4
- Limiter names and numbers (pfSense `read_dummynet_config`) are cached in
  `/var/run/scg_dn_names.json` until `config.xml` or the loaded limiter rules
  change (issue #16). On a busy system the lookup took 7–9 s; Limiter Live
  did it on every refresh (high php-fpm load), and the Autorate gateway
  processes stood still while doing it. Now only one process computes after a
  change (the others wait for its result); the gateway processes never
  compute themselves, the parent process keeps the cache current.

## 0.7.3
- Autorate (issue #16), fewer processing pauses:
  - When throughput comes from the interface counters (the usual case), the
    limiters are read with `dnctl` every 2 s instead of every tick; under
    load `dnctl` often waits for the kernel. A reset of the bandwidth by a
    filter reload is still noticed within 2 s.
  - Limiter names and numbers (`read_dummynet_config`) are looked up only
    when the configuration changes, else every 5 min (was every 30 s).
  - Pauses over 1 s are written to the system log with the time per section;
    `stalls` in the status file also keeps the longest pause per section
    (`maxby`).

## 0.7.2
- Limiter Live (issue #23): **Reset states** also for VPN tunnels. It ends
  all states of the tunnel interface and the matching inside states
  (LAN/VLAN), so connections restart through the current queues and line.
  The tunnel's own transport on the physical WAN is not touched; physical
  WANs still have no button.

## 0.7.1
- Autorate (issue #16): the service records why samples are discarded. Each
  processing pause over 20 ms is counted (`stalls` in the status file: count,
  longest in ms, and the section that took most of the time: `gwstatus`,
  `route`, `resolve`, `dnctl`, `setbw`, `tick`, `files`, `status`, or
  `other` when no measured section explains at least half of the pause, e.g.
  the process did not get CPU time). Measurement only, no change in control.

## 0.7.0
- **Queues per gateway** (issue #20, design in `docs/design-0.7.0.md`): new
  shaping mode next to the old one. Limiters are assigned to gateways
  (System > Routing) instead of to interfaces; the interface rules only mark
  traffic with interface and class (pf tag); on each gateway interface
  floating `match out … tagged` rules put it into the class queues of that
  gateway's limiters (`D<n>_/U<n>_<tag>_<class>`). The queue follows the line a
  connection actually leaves through (failover, load balancing). VPN gateways
  can follow a gateway group (OpenVPN client over a failover group): their
  rules switch to the active member's limiters. Latency probes per gateway.
- Gateways can be marked **"Limited data volume"**: Autorate pings such a
  line only with the echo targets, once per second, and not at all while it
  is idle; no reflectors, no latency probes, no reflector selection, no speed
  test.
- **Autorate per gateway, several at once** (issue #22): one Autorate
  process per gateway with its own limiters (a parent process starts and
  watches them). Each gateway has its own min/base/max, learned base, base
  latency, minute history and reflector selection, and pings from its own
  interface address (pfSense sends it out of that WAN). A gateway is
  controlled whenever it carries traffic – also a gateway marked down that
  still carries traffic; online without traffic = idle, reported down
  without traffic = limits at base. pfSense decides which gateway is used;
  there is no active/standby switching any more. Latency per interface runs
  on the gateway with the default route.
- Autorate page: state of every gateway (controlling, idle, pings sleeping,
  gateway down, paused, off) with current limits; "Select reflectors now"
  per gateway. The **maximum** per gateway is the bandwidth of its limiter
  (Firewall > Traffic Shaper > Limiters), shown read-only; only minimum and
  base are entered.
- Reflector selection: postponed while the line is congested (congestion
  window or a cut in the last 2 minutes; under congestion every candidate
  looks slow); if the country lookup over a gateway fails, the country of
  the last selection is used instead of the worldwide list; clearer error
  when all candidates lose too much in the long test.
- Reflector selection per gateway runs in parallel (one lock per gateway);
  "selection running" only shows for that gateway. The long test checks the
  candidates in groups of four (the rate the service uses later) for 10 s
  each, with the line's own loss (echo targets) added to the 5 % limit;
  values of a failed test are kept in the selection file (`failed`). While a
  selection runs, the Autorate page checks every 3 s and reloads itself when
  it has finished.
- Limiter Live: state per limiter pair, one Autorate block per
  gateway, gateway selector for the graphs (5 min, history, latency).
- Class Generator: tag prefilled from the interface name; WAN members of
  gateway groups are not offered as shaped interfaces.
- Limiter Live: limiter panels with gateway names, classes and totals over
  all limiter pairs, data cap / sleeping pings.
- Autorate page: "Measure throughput at", "Ping interval" and "Congestion
  threshold" were hidden with ping type Echo since 0.6.12.
- `tests/run.sh` also fails on PHP parse errors.
- Autorate keeps the **base latency per line** (each gateway; in the single
  mode the main WAN and the failover line): a slower backup line learns its
  own base latency instead of inheriting the main line's, which made every
  ping look like congestion and pushed the limits and the learned base to the
  minimum. Learned base per gateway from earlier 0.7.0 test builds is reset
  once.

## 0.6.26
- Reflector selection is skipped while the default route uses another WAN
  than the measured one (failover to a backup line): the list download and
  test pings would cost the backup line's data volume and pick reflectors
  by its latencies. The old selection stays; the page shows the reason.
  A selection made over another WAN (recorded in the selection file) is
  renewed automatically once the main WAN is back (issue #20).

## 0.6.25
- Autorate, failover (gateway groups): the service checks every 5 s which
  interface the default route uses. If it is another physical WAN than the
  measured one (e.g. a group fails over from cable to LTE/5G; two equal
  results in a row), Autorate either keeps controlling the same limiters
  within new **backup values** (min/base/max per direction, own learned
  base, throughput measured at the backup interface), so the class weights
  also work on the backup line, or, without backup values, pauses control.
  Data volume: only the echo targets are pinged, once per second;
  reflectors and latency probes pause. Back on the main WAN everything
  returns, with the main learned base. Shown on the Autorate page and in
  Limiter Live; logged in the system log (issue #20).
- Interfaces whose gateway is a member of a gateway group count as WAN
  (Limiter Live totals, latency probe rules), also when the gateway is only
  set under System > Routing.

## 0.6.24
- Limiter Live, Interfaces: interfaces with policy routing show which
  gateway their current connections use, e.g. "via VPN_A 80 % · VPN_B
  20 %"; VPN tunnel rows show which interfaces' traffic they carry. Taken
  from `route-to` in the pf states (queried every 6 s while the Interfaces
  or Connections panel is shown).

## 0.6.23
- Limiter Live, Interfaces: a "Reset states" button per shaped and
  unshaped interface ends all connections of that interface (and their NAT
  states at the WAN), so they restart through the current queues; with
  confirmation (issue #18).
- Limiter Live: new panel "Connections that may bypass the limiters". pf
  does not show which connection uses which queue, so it lists candidates
  from `pfctl -vvss`, sorted by rate, each with a "Kill" button:
  connections of shaped interfaces that started before the last
  "Generate / Update" (may have no or an outdated queue), connections
  started from the internet (port forwards, not shaped, see issue #19) and
  connections of pfSense itself (e.g. VPN tunnels). Queried every 6 s only
  while the panel is shown.
- "Generate / Update" stores its time (`/var/db/scg_applied`).

## 0.6.22
- Reflector health checks (no answer, high loss, high base latency) are
  skipped while Autorate is paused (speed test) and for 10 s after it, and
  in the first minute after the service starts. A reflector counts as "no
  answer" only if the echo targets answered in the same time. Before, a
  stretch of seconds-long delays (speed test upload, heavy congestion)
  right after a restart replaced and excluded all four good reflectors
  (issue #15).
- Replacements because a reflector stopped answering are logged too.

## 0.6.21
- Pinger diagnostics: a reply counts as "stray" only when it comes from one
  of the service's own Autorate targets and carries an ICMP ID the service
  gave that target (current or previous generation). Before, replies to
  other programs' pings (gateway monitoring, the reflector selection) were
  counted too and filled the per-target list with foreign addresses.

## 0.6.20
- Autorate pings get their own ICMP ID per target, renewed every 5 minutes
  (new pf states). Before, all Autorate pings ran under one ID for hours;
  the same reflectors lost about a quarter of their replies inside the
  service but almost none in a separate process with a fresh ID (issue #15).
- Replaced reflectors are stored in the selection file and skipped for
  7 days, also after a restart and in new selections; before, a restart
  brought them back from the old selection.
- Reflectors whose base latency is more than 30 ms above the median of the
  others are replaced (an overloaded host had drifted to a 210 ms base).

## 0.6.19
- Reflector selection, second stage: the best 12 candidates are pinged for
  20 s at the real rate (5/s each); only those with at most 5 % loss are
  kept (`longtest` in `/var/db/scg_ts_reflectors.json`). Three short rounds
  accepted hosts that lose up to a third of their replies (issue #15).
- Pinger diagnostics: failed sends are counted with their error code
  (`senderr` in the status) instead of later counting as loss; replies with
  the service's ICMP ID that match no request are counted as "stray"
  (per target in `pcount`).
- New CLI `shaperclassgen_autorate.php probe <ip> [ts|echo] [count]
  [interval ms]`: the service's pinger against one host in its own process,
  to tell network loss from loss inside the running service.
- Autorate page: redirect after Save, Restart and "Select reflectors now";
  reloading the page no longer submits the form again (which saved the
  settings and restarted the service).

## 0.6.18
- READMEs: credit for cake-autorate (OpenWrt, lynxthecat and contributors),
  which inspired Autorate (independent implementation for dummynet, no code
  taken), and for the timestamp reflector list by tievolu.

## 0.6.17
- Autorate, ICMP timestamp: a reflector is only replaced for loss when it
  loses clearly more than the other targets in the same check (> 10 % and
  more than twice the median loss of all Autorate targets, reflectors and
  echo targets, plus 5 points; at least 100 pings). With a fixed 10 % limit,
  general packet loss during downstream congestion replaced good reflectors
  and used up the spares (issue #15).
- Cut log: decreases decided by the window majority (no median available)
  are labelled `window` instead of `owd`.

## 0.6.16
- Autorate, ICMP timestamp: when the timestamps say that no direction is
  clearly congested (both median rises below half the threshold) although a
  few round-trip samples spiked, nothing is lowered any more (state "short
  spike, no direction clearly congested"). Before, the last direction was
  reused or the load rule applied, which lowered upload and download on
  short spikes. The last direction is now only held when timestamp data is
  missing (issue #15).
- Reflectors that lose more than 10 % of their replies (at least 100 pings
  since the last check) are replaced by a spare. Some hosts rate-limit
  timestamp replies; two such reflectors showed about 27 % loss and made up
  the whole "loss" of the latency panel.
- Latency per interface: in timestamp mode the WAN reference row shows the
  echo targets (which the probes ping) instead of the reflectors.
- Limiter Live shows the package version in the top right corner.

## 0.6.15
- Speed test: Autorate stays paused 6 s after the test. The modem buffer is
  still full of the test upload at that moment; Autorate took that for
  congestion, lowered the upload and dropped its learned base after every
  test (issue #15).
- Autorate, ICMP timestamp: in heavy upload congestion replies come late or
  not at all, so direction data was missing for a few seconds and Autorate
  fell back to "lower every loaded direction", cutting the download too.
  The last direction found from timestamps is now held for up to 10 s
  (label "held" in Limiter Live).
- Pings count as lost after 4 s instead of 2 s (upload congestion on cable
  lines can exceed 2 s).
- Diagnostics: sent/answered/late counts per target, separately for
  Autorate pings and latency probes (`pcount`; Limiter Live shows the loss
  since service start per target), and the last 20 decreases with their
  reason (`cuts`: owd, held, load, lowload) in `/var/run/scg_autorate.json`.

## 0.6.14
- Autorate, ICMP timestamp: steadier direction decision (issue #15). The
  direction is now taken from the median over the reflectors of each
  reflector's average in the last second, instead of a vote over the last
  6 single samples; one outlier reflector no longer turns "upload" into
  "both directions". A direction only counts as congested when its own rise
  is at least half the threshold (and at least a quarter of the total).
- Pinger: 1 MB receive buffer on the raw socket, so replies are not dropped
  while the service is briefly busy. Replies that arrive after the 2 s
  timeout (already counted as lost) are counted separately for Autorate
  pings and latency probes (`late` in the status, shown in Limiter Live) to
  tell local delays from real loss.

## 0.6.13
- Autorate service: config changes were never picked up on pfSense 2.9
  (issue #14). The service re-read the configuration with `parse_config()`,
  which no longer exists there; it skipped silently and kept the config it
  had at start. Latency probes then kept the DSCP values and limiter numbers
  of the old rules (wrong queues, implausible queue delays) and the table
  could stay empty after "Generate / Update" until the service was
  restarted. Now `config_read_file()` (pfSense 2.7+) is used, with
  `parse_config()` only as fallback on older versions; a failed re-read is
  logged and retried.
- Apply, "Remove generated objects" and the limiter re-create signal the
  service (`/var/run/scg_autorate.reload`): within one control tick it
  re-reads the configuration, maps the limiters again and gives the probes
  new ICMP IDs.
- Status: the last "reapplied after filter reload" event is kept with time,
  direction, kernel and expected bandwidth (`lastreset` in
  `/var/run/scg_autorate.json`) to see why the counter rises.

## 0.6.12
- Autorate: new ping type **ICMP timestamp** (issue #15). Timestamp replies
  (ICMP type 14) carry the reflector's receive and transmit time, so the
  delay is split into upload and download. The clock offset cancels out
  against a per-reflector upload baseline that follows clock drift while the
  line is clean. Congestion is still detected from the round-trip time; the
  direction that carries the rise is the one that is lowered, the other
  direction holds ("congestion in the other direction"). Without timestamp
  data the previous load rules apply.
- Reflectors from github.com/tievolu/timestamp-reflectors (downloaded by the
  pfSense weekly, filtered to the WAN country from the Cloudflare trace or a
  set country; sub-region or worldwide if the country has too few). The
  selection (`shaperclassgen_autorate.php select`, run in the background by
  the service, daily and when reflectors fail) tests 100 random entries three
  times and keeps the 4 with the lowest, stable RTT and a steady clock,
  preferably from different /16 networks, plus spares. Fixed reflectors can
  be entered instead.
- The echo targets keep running in timestamp mode as fallback (used for
  control when no reflector answers) and as the reference for the latency
  per interface, whose probes stay echo pings.
- Limiter Live shows upload and download delay rise per reflector and in the
  10-second figures, and which direction is congested.

## 0.6.11
- Releases also contain `pfSense-2.9.0-pkg-ShaperClassGen.pkg` (same
  FreeBSD 16 base as 2.9.1).

## 0.6.10
- Tested on pfSense CE 2.9.1 (FreeBSD 16): class generator, CoDel on the
  queues, Autorate, Limiter Live and speed test work. Releases now also
  contain `pfSense-2.9.1-pkg-ShaperClassGen.pkg`.

## 0.6.9
- Releases contain a ready-made package per pfSense version
  (`pfSense-<version>-pkg-ShaperClassGen.pkg`, first: CE 2.8.1), built by a
  GitHub Actions workflow on FreeBSD when a release is published. Install
  with `pkg-static add <URL>`; no download and build on the box needed.
- `install.sh --build <ABI> <file>` only builds the package (used by the
  workflow); `tools/release_targets.txt` lists the pfSense versions and
  their pkg ABI, `tools/build_release.sh` builds all release assets.

## 0.6.8
- Limiter Live (test): the fair-share tick is computed like WF2Q+ shares the
  limiter. Queues that use less than their offered share and do not drop
  are satisfied and leave the rest to the others by weight; this repeats
  until no queue is left over. Before, queues with a high weight and only a
  trickle of traffic (e.g. latency probe pings) counted fully and pushed
  every other tick far too low. Idle queues show what they would get if
  they started (issue #13).

## 0.6.7
- Limiter Live (test): each queue bar has a tick at the queue's fair share,
  i.e. limiter bandwidth × weight ÷ sum of the weights of the active queues
  (above 5 Kbit/s). Bar colour: red = drops now, orange = at or above the
  share, green = below, grey = idle; the tooltip shows rate, fair share and
  drops/s. A queue past its tick is normal when other queues leave
  bandwidth unused. Helps to tell a queue held back by the shaper from one
  that does not ask for more (issue #12).

## 0.6.6
- Limiter Live: every panel (latency graphs, latency per interface, Autorate,
  Interfaces, Classes per interface and each limiter) has a *Show* checkbox
  in its heading. Hidden panels shrink to the heading; the choice is
  remembered per browser (issue #11).

## 0.6.5
- README: corrected the note added in 0.6.4. A filter reload or rule/alias
  change under load keeps CoDel; only changed queues or limiters lose it,
  and the Class Generator repairs those since 0.6.4 (tested under load:
  *Filter Reload* and *Generate / Update* with a changed weight keep CoDel
  on all queues).

## 0.6.4
- Re-creating limiters (0.6.3) now loads the queues *before* the limiter.
  In pfSense's order (limiter, scheduler, queues) the first packet that
  reaches the new scheduler blocks CoDel for the remaining queues, so under
  load the repair did not work. Queues loaded without their scheduler get
  CoDel and are attached when the limiter is created (tested under load:
  all queues of the limiter with CoDel). Only the affected limiters are
  reloaded; the running Autorate bandwidth is written into the limiter line
  directly (issue #9).
- README: a filter reload under load can lose CoDel too.

## 0.6.3
- CoDel on the child queues was lost whenever queues were changed while the
  limiter carried traffic: the kernel refuses AQM then
  (`config_aqm: flowset busy`) and the queue ran as tail drop with its full
  queue length, i.e. with much higher latency under load (issue #9).
  - The Class Generator re-creates the affected limiters after
    *Generate / Update* (delete and reload within milliseconds; running
    Autorate bandwidths are kept, queue numbers and firewall states stay).
  - Limiter Live detects queues without AQM (`dnctl queue show`), marks them
    with *no AQM* and offers *Re-create limiters*.
  - README: the console message is not harmless after all; explained.

## 0.6.2
- Latency per interface: each interface is compared with the WAN reference
  over the same time span. After a speed test the reference still contained
  the latency of the test while the probes had been paused, so the queue
  delay was negative for up to 10 s (issue #7).
- Limiter Live: idle threshold for queues raised to 5 Kbit/s. The probe
  pings of *Latency per interface* alone put ~2 Kbit/s into each probed
  queue, so these queues were never hidden (issue #8).

## 0.6.1
- Limiter Live: a queue counts as idle below 1 Kbit/s (before: only at
  exactly 0 bit/s and no flows), so *Hide idle queues* also hides queues
  with a few bit/s of background traffic. Selectable next to the checkbox:
  *below 1 Kbit/s and no flows* keeps queues with an assigned connection
  visible, to check the classification (issue #6). Matrix cells use the
  same threshold.

## 0.6.0
- Limiter Live: latency per interface, measured through a selectable queue
  of each interface (default: the interactive class, qInteractive or
  qOthersHigh, to show what prioritized traffic gets; issue #4). Optional in
  the Class Generator (*Options*):
  one floating match rule per interface (WAN side, direction out, ICMP echo
  request from pfSense itself, own DSCP value from DSCP pool 2). The Autorate
  service pings the Autorate targets ~5x/s per interface with that DSCP value
  and a separate ICMP ID per interface. New panel with a WAN reference row,
  average/P95 bar, queue delay (red above 25 ms) and a 2-minute sparkline;
  status JSON contains `iflat`.
- Class Generator preview shows direction, DSCP and destination *any*
  correctly.
- Limiter Live: the Interfaces panel can be collapsed with a *Show*
  checkbox in its header, like *Classes per interface* (remembered in the
  browser).

## 0.5.9
- Generated rules keep their tracker ID and creation time when the classes
  are applied again, as long as the rule itself is unchanged. Before, every
  apply gave all generated rules new tracker IDs, so tools that identify
  rules by tracker (e.g. the Home Assistant pfSense integration, which
  creates a switch per rule) saw new rules each time. Changed rules get a
  new tracker that was never used by a previous rule.

## 0.5.8
- Speedtest: manual test can run *exclusive*. All limiters are throttled to
  8 kbit/s for the duration of the test and restored afterwards (also on
  abort, and by the Autorate service once the pause has expired), so the test
  measures the full line. Scheduled tests are never exclusive.

## 0.5.7
- Limiter Live: priorities, shaped interfaces and limiter assignment are
  refreshed with every live query. The matrix marks interfaces whose running
  queues do not match the saved priority/weights yet ("not applied") or that
  are no longer enabled ("not in settings"). Reload hint after a language
  change.

## 0.5.6
- No PHP crash report while the package is being updated: pages answer 503,
  CLI scripts exit quietly while library files are missing.

## 0.5.5
- History graph in Limiter Live (test): latency and throughput over 1–48 h
  from per-minute values stored by the Autorate service.
- Congestion threshold line in combined graphs is gray.

## 0.5.4
- Combined graph in Limiter Live (test): latency (ms) and throughput/limit
  of both directions (% of the Autorate maximum) over the last 5 minutes.
- Autorate keeps 5 minutes of latency history.

## 0.5.3
- Autorate graphs in Limiter Live are complete when the page is opened (the
  service keeps 5 minutes of limit and throughput).

## 0.5.2
- First public release on GitHub, English and German README, screenshots.
- Game servers field (all traffic to given servers, e.g. Minecraft Java).
- Minecraft ports (Java TCP 25565–25600, Bedrock UDP 19132–19133).
- Publisher network lists that are empty are skipped with a message;
  Ubisoft preset removed.
- English menu entries and package description.

## 0.5.1
- Real-time devices "UDP only" (UDP except 443).
- Game networks by publisher ASN as URL table aliases (UDP except 443).
- Current vendor port lists (Steam, PSN, Xbox, Riot, Call of Duty); wizard
  list kept as legacy.

## 0.5.0
- Class schemes: 4 classes (qRealtime, qInteractive, qDefault, qBulk) or the
  7 wizard classes; qACK renamed qControl; automatic conversion when
  switching.
- Autorate: "From limiter" minimum 5 % (at least 1 Mbit/s); lowering when the
  line is far below the limit already from 2 % load and 0.5 Mbit/s.
- Speed test runs with HTTP errors count as failed.

## 0.4.x
- Periodic speed test (Cloudflare via curl) with history graphs; Autorate
  pauses during the test. Browser user agent and referer for Cloudflare.

## 0.3.x and earlier
- Class Generator with wizard matchings as floating match rules at the top
  of the floating list; Limiter Live; Autorate with learned base and
  measuring mode; English/German GUI.
