# pfSense Limiter Toolkit – notes for development

pfSense package `pfSense-pkg-ShaperClassGen` (pfSense CE 2.7–2.9, FreeBSD,
PHP 8). Traffic shaping with **limiters** (dummynet, WF2Q+), not ALTQ.
User-facing documentation: `README.md` (English) and `README.de.md` (German).
History of changes: `CHANGELOG.md`.

## Rules

- **General, not tailored:** no interface names, addresses, providers or
  measured values from a particular network in code, docs or tests, because
  the package is public and must work for any setup.
- **Texts:** source texts are English. Every user-visible text goes through
  `scg_t('…')` in PHP or `t('…')` in page JavaScript; the German translation
  goes into `scg_dict_de()` in `shaperclassgen_i18n.inc`, because the GUI
  follows the pfSense language setting. Literal `%` in a text with `scg_t()`
  is written `%%` and gets a dummy `''` argument, because the text is then
  used as a format string. Run `tools/i18n_check.py`. Add the translations of
  texts passed as variables (`scg_t($d['label'])`, class hints, scheme labels)
  by hand, because the checker does not find them.
- **Generated floating match rules go to the top of the floating list**,
  because users keep their pass/block quick rules below. Existing separators
  are shifted by the number of generated rules, because they are stored by
  position.
- Generated objects are marked: queue descriptions start with `[SCG]`,
  rule descriptions with `SCG Pipe U/D_<tag>_<class> …` (max 52 chars),
  aliases with `[SCG]` in the description. Only marked objects are ever
  replaced or removed, because everything else belongs to the user.
- Limiters themselves: **Tail Drop**. CoDel on child queues is fine, but
  changed limiters must go through `scg_dn_recreate()`, because the
  kernel only attaches AQM while the limiter's scheduler has no instance
  (no traffic yet); a queue changed later keeps the AQM flag without AQM
  (`dnctl queue show` line ends empty). `scg_dn_recreate()` deletes the
  affected limiters and loads their lines from `/tmp/rules.limiter` in the
  order **queues first, then pipe/sched** (a queue without scheduler gets
  its AQM unchecked and is attached when the scheduler is created; pfSense's
  own order pipe → sched → queue loses that race under load; reloading
  unchanged limiters keeps CoDel, tested under load). Running
  bandwidth goes into the pipe line. Called after apply and from Limiter Live.
  Autorate only changes limiters (pipes), never queues, because changing a
  queue would lose its AQM.
- Limiter Live: queues sorted by weight; interfaces grouped
  WAN → VPN → shaped → not shaped, by name; matrix by priority, because the
  order must stay stable while the values change. "Not shaped" sums are always
  shown, because they reveal traffic that bypasses the limiters. Red stays red
  (`#ff5c5c`) but readable, because it is the warning colour.
- Commits: no links to AI sessions (e.g. `Claude-Session:` lines), because
  they point to private conversations and help no reader. Keep
  `Co-Authored-By` if used.
- Version number lives in three places: `SCG_VERSION` in
  `files/usr/local/pkg/shaperclassgen.inc`, `VERSION=` in `install.sh`, and
  the intro line ("version x.y.z") of both READMEs. Change all of them
  together, because GUI, package and docs would otherwise contradict each
  other. Add an entry to `CHANGELOG.md` (short; it keeps only the recent
  versions, because older ones are in the Git history).
- **Docs describe the current state only**, short: no history of earlier
  steps, versions or issue numbers in the READMEs, because readers want to
  know how it works now. Only the latest release is kept on GitHub (older
  releases and tags are deleted after a new one), because nobody should
  install an outdated package by mistake.

## Files

| File | Purpose |
|---|---|
| `files/usr/local/pkg/shaperclassgen.inc` | Core: settings (base64 JSON in `installedpackages/shaperclassgen/settings`, backup `/conf/shaperclassgen.json`), class schemes, app/game/P2P lists, plan builder, apply/remove, dnctl parsing, interface helpers |
| `files/usr/local/pkg/shaperclassgen_autorate.inc` | Autorate service: pinger, control loop `SCGAutorate`, status `/var/run/scg_autorate.json`, minute history `/var/db/scg_autorate_history.jsonl` (48 h), learned base `/var/db/scg_autorate_baseline.json` |
| `files/usr/local/pkg/shaperclassgen_autorate.php` | CLI for the service: `run`, `restore`, `enabled` |
| `files/usr/local/etc/rc.d/scg_autorate.sh` | rc script, `daemon -f -r -R 5` |
| `files/usr/local/pkg/shaperclassgen_speedtest.inc/.php` | Speed test (curl to speed.cloudflare.com, cron), results `/var/db/scg_speedtest.jsonl` |
| `files/usr/local/pkg/shaperclassgen_i18n.inc` | `scg_lang()`, `scg_t()`, tabs, German dictionary |
| `files/usr/local/www/firewall_shaper_classgen.php` | Class Generator page |
| `files/usr/local/www/firewall_shaper_autorate.php` | Autorate settings page |
| `files/usr/local/www/status_limiters_live.php` | Limiter Live (polls `?getstats`, `?longhist`) |
| `files/usr/local/www/status_speedtest.php` | Speedtest page |
| `files/usr/local/pkg/shaperclassgen.xml`, `info.xml`, `priv.inc` | Package metadata, menus, privileges |
| `install.sh` / `uninstall.sh` | Builds a real pkg on pfSense (`pkg create`) and installs it; `--build <ABI> <file>` only builds |
| `tools/build_release.sh`, `tools/release_targets.txt`, `.github/workflows/release.yml` | Release assets: one package per pfSense version |
| `harness/` | Quality gate (`gate.py`, checks in `gate.json`) and generator for tool-specific agent files (`sync.py`) |
| `tests/` | Stubs, fakes and smoke tests (see below) |
| `docs/images/` | README screenshots (polished GUI screenshots) |

## Design decisions

- **Limiters classify per state, not per packet.** No real TCP-ACK class is
  possible (only ALTQ can); the control class holds DNS, DoT, NTP, ICMP.
- **Direction:** match rules on the LAN-side interface, direction *in*;
  in pipe = upload queue, out pipe = download queue. The last matching match
  rule wins; later pass rules without pipes keep the assignment.
- **Structural changes need a state reset** (pfSense renumbers dummynet
  queues; states store numbers). Bandwidth changes apply live.
- **Class schemes:** `simple` (qRealtime 100, qInteractive 50, qDefault 20,
  qBulk 2; default for new installs) and `classic` (7 wizard classes,
  qACK renamed qControl). Settings without `scheme` are classic. Roles
  (`control`, `voip`, `games`, `interactive`, `default`, `low`, `p2p`) map to
  classes per scheme (`scg_role_class`).
- **Games:** pf cannot detect applications (Layer7 was removed in pfSense
  2.3). Options: real-time devices with "UDP only" (UDP except 443, so
  downloads/QUIC stay out), publisher networks by ASN as URL table aliases
  (UDP except 443, empty lists are skipped), vendor-documented ports,
  own game servers (alias `SCG_GAMESERVERS`, all protocols). Only ASNs that
  really belong to a publisher are presets; hosting companies are not.
- **Autorate:** ICMP to 2–3 reflectors; congestion = several of the last
  samples above baseline + threshold. Decrease to achieved × factor when
  load ≥ 50 %; if the line delivers far below the limit, cut the most used
  direction after 2 s once it reaches 2 % of the limit and 0.5 Mbit/s.
  Increase +2 %/tick under load; idle decays to the (learned) base.
  Throughput measured at the WAN interface (VPN tunnels excluded).
  Paused during speed tests (`/var/run/scg_autorate.pause` with expiry).
- **Ping type ICMP timestamp** (`pingmode` = `ts`): reflectors (role `ctl`)
  get type-13 requests; upload rise = (t2 − t1) − per-reflector upload
  baseline, download rise = RTT rise − upload rise. The upload baseline only
  follows while the RTT rise is below half the threshold (clock drift).
  Bloat is still decided by RTT; the direction (`bloatDir`) comes from the
  median over reflectors of each one's 1-s average (`owdMedian`), a
  direction counts with a rise ≥ threshold/2 and ≥ 25 % of the total; the
  window majority is only the fallback. Only that direction is lowered.
  Medians present but no direction ≥ threshold/2 → `bloatDir` both false,
  nothing is lowered (`bloat_unclear`). Reflectors are replaced by spares
  when they lose > 10 % and > 2 × median loss of all Autorate targets + 5
  points per check (≥ 100 pings, `scg_ar_lossy`), or base latency > median
  of the others + 30 ms; replaced ones are excluded for 7 days in the
  selection file. Autorate pings use one ICMP ID per target (`icmpId0`,
  residue 32..63 mod 64, probe channels 1..31), renewed every 5 min.
  Without fresh timestamp data the last direction is held 10 s
  (`SCG_AR_DIR_HOLD`); pings time out after 4 s; the speed test keeps
  Autorate paused 6 s after the test (`SCG_ST_RESUME_GRACE`). Echo targets
  get role `ref` (fallback when no reflector answered for 5 s, reference for
  latency per interface). Reflector list from tievolu/timestamp-reflectors is
  downloaded, never shipped (no license); selection runs as
  `shaperclassgen_autorate.php select` in the background
  (`/var/db/scg_ts_candidates.json`, `/var/db/scg_ts_reflectors.json`).
- **Latency per interface** (option `latprobe`): one match rule per shaped
  interface on the gateway interfaces, direction out, ICMP echoreq from
  `(self)`, own DSCP (pool 2, max 16) → `U/D_<tag>_<class>`; class selectable
  (`latclass`, default = interactive role via `scg_latprobe_class`). The service
  reads its channels from the *applied* rules (`scg_latprobe_channels`), not
  the settings. Each channel needs its own ICMP ID (pf keys ICMP states by
  ID; a shared ID would reuse the unmarked state without queue); IDs rotate
  every 5 min and on config changes.
- **Connections from the internet (issue #19, option `inbound`, default
  on):** `scg_inbound_rule()` – match *in* on the gateway interfaces,
  destination `network` = the shaped interface, dnpipe = `D…_qDefault`,
  pdnpipe = `U…_qDefault` (in on the WAN = download). rdr is applied before
  filtering, so the rule sees the inside host; inside-started connections
  only meet their WAN state. Gateway mode: one rule per gateway (`scg_gw`
  set, so the follow refresh replaces it). `scg_conn_list` drops port
  forwards to shaped interfaces once such rules are applied
  (`scg_is_applied_inbound`) and the state is newer than `scg_applied`.
- **Connections (Limiter Live):** pf states from `pfctl -vvss`
  (`scg_states_parse`); pfctl does not print a state's dummynet queue, so
  `scg_conn_list` shows candidates (older than `/var/db/scg_applied`, port
  forwards = WAN in-state with rdr, pfSense itself = WAN out-state without
  NAT). Kill by state ID (`pfctl -k id -k <id>/<creatorid>`, both the
  interface state and its WAN/inside pair); reset per interface with
  `pfctl -i <real> -Fs` plus the WAN NAT pairs; on a VPN tunnel the tunnel states plus the paired inside in-states (`scg_tunnel_reset_states`), never a physical WAN. AJAX POSTs send the
  csrf-magic token.
- **Failover (gateway groups):** the service compares the default-route
  interface (`route -n get default`, every 5 s, 2 equal results) with the
  measured WAN; another physical WAN (not a tunnel) = failover.
  `SCGAutorate::setFailover` swaps min/base/max to the backup values
  (`bk`) on the same pipes with a separate learned base (`learned_bk` in
  the memory file), or pauses control (state `failover`). Echo targets only,
  1/s; reflectors and latency probes pause. Gateway-group members count as
  WAN (`scg_gwgroup_ifaces`); gateways for static routes on internal
  interfaces do not.
- **Queues per gateway, Autorate (0.7.0, issue #22):** pfSense decides
  which gateway is used; the toolkit follows. `run` in mode `gateway` is a
  parent (`scg_ar_run_parent`) that starts one child per
  `scg_ar_gw_controllers()` entry (`shaperclassgen_autorate.php gw <name>
  <ppid>`, `scg_ar_loop` fixed to that gateway), restarts dead children,
  runs the VPN follow refresh and writes the main status (primary child's
  status + `multi`, `primary`, `gws`). Children: own files via
  `scg_ar_gw_path` (status, memory, history, reflector selection), raw
  socket bound to the gateway interface address (pfSense's route-to for
  traffic from the firewall's own WAN address sends it out of that WAN),
  replies filtered by destination, ICMP id base `(pid*64)&0xffff`,
  `gwstate` control (carries traffic) / idle / sleeping / down / paused;
  latency probes in every child through its own queues (issue #24): the
  primary child (default route) probes all interfaces, the others only
  interfaces with traffic through their queues in the last 5 min
  (`scg_ar_lat_activity`, `dnctl queue show` every 10 s). Children exit
  and restore their limiters when the parent is gone.
- **Processing pauses (issue #16):** the loop times its sections
  (`gwstatus`, `route`, `resolve`, `dnctl`, `setbw`, `tick`, `files`,
  `status`); pauses > 20 ms are counted in `stalls` (attributed to the largest
  section, `other` = no CPU time), pauses > 1 s go to the system log. With
  throughput from interface counters `dnctl show` runs every 2 s (cache kept
  in step with own `set_bw`). `scg_dn_names()` is cached in
  `/var/run/scg_dn_names.json` (key: mtime of config.xml and
  `/tmp/rules.limiter`, flock so only one process computes; it can take
  seconds); gateway processes call it with `$stale_ok`, the parent refreshes.
- **Learned base recovery (issue #25):** `recoverAfter` (300 s) after the
  last cut, the last bloat under load (≥ 50 %) and the service start, a
  learned base below the configured base moves towards it with time constant
  `recoverTau` (600 s) while load < 50 % and no bloat; like cake-autorate's
  return to the base rate at low load. Bloat at low load and load without
  bloat only pause it (issue #42: idle spikes must not restart the wait). `idlemode`
  (`scg_ar_idlemode`, issue #26): `learned` (above, idle step 5 % of the gap
  per tick), `base` or `limiter` (limiter bandwidth clamped to min/max), both
  20 % per tick; settings without `idlemode` follow `learnbase`.
- **VPN transport (issue #29):** `scg_gw_vpn_transport()` reads the OpenVPN
  client/server `interface` (by vpnid from `ovpnc<n>`/`ovpns<n>`, VIPs resolved
  to their interface): group → follow it, WAN interface → share that WAN's
  limiters, `any`/unknown/WireGuard → `SCG_GW_DEFAULT`. The page shows it as
  the recommendation per VPN gateway; nothing is preset: gateways missing in
  the settings and all non-default gateways in `scg_gw_prefill()` start not
  shaped, the hint is only yellow for a shaped gateway that differs (issue #34).
  OpenVPN servers (`server` = true): info hint without
  warning (issue #30).
- **Fewer rules (issue #32):** `scg_port_alias_specs()` turns the port
  entries of each class into port aliases `SCG_P_<class>_<TCP|UDP|TU>[_SRC]`
  (single port → no alias) plus `SCG_P_NOQUIC`; alias descriptions end with
  `SCG_ALIAS_HINT`. Gateway mode: `scg_gw_rule_sets()` merges targets with the
  same pair and IP version into one rule set (`interface` comma list,
  `scg_gw` = gateways comma-separated); `scg_gw_follow_refresh()` rewrites
  all rules with `scg_gw` when a follower changes pair.
- **Templates (issue #33):** settings key `templates` (id => normalized
  template, `scg_tpl_check()`); `scg_games_all/p2p_all/others_all($s)` = built-in
  lists + `scg_tpl_items()` (entries in the built-in format, `role`, `tpl`).
  Use the `*_all` functions wherever the lists are shown or read. App classes
  of templates are restored in `scg_load_settings()`; template ASNs feed
  `scg_gamenet_asns()`. Import/remove/export run in the Class Generator page
  (own form, `?tplexport=<id>|all`). Example files in `templates/`.
- **Orphaned objects (issue #35):** `scg_orphans($s)` finds generated rules
  (interface/`scg_gw`/inbound network missing, or tag of a deleted interface),
  generated queues (tag of a deleted interface, or limiter used only by
  deleted gateways) and settings entries of interfaces/gateways that no longer
  exist (`scg_if_existing()`, `scg_gw_existing()` incl. disabled gateways).
  `scg_remove_orphans()` drops the settings entries and runs `scg_apply()`
  (or `scg_remove_all()` if nothing is left). `scg_build_plan()` filters
  `vlans` to existing interfaces first; `scg_gw_follow_refresh()` drops
  deleted gateways from the follow file, builds only from existing ones and
  logs skipped settings (orphaned) – they are never created again.
- **Default mode:** new installs (no saved settings) start in `gateway` mode
  with `scg_gw_prefill()`; saved settings without `mode` stay `single`
  (issue #31).
- Package version is printed below the tabs by `scg_tabs()` (issue #27).
- **No ping answers (issue #47):** no answer from any control target for
  `SCG_AR_BLIND` (5 s) = `blind` (not while paused or sleeping): no increase
  above the idle target, no learning; state `no_answer`, status `blind`, one
  log line on entry/exit, Limiter Live label.
- **Address family of fixed-address rules (issue #46):** device and penalty
  rules use `scg_addr_ipproto()` (IPv4 → inet, IPv6 → inet6, alias → inet46);
  an IPv4 source in an inet6 rule makes pf reject the whole ruleset.
- **"Not shaped" breakdown (issue #18):** `scg_conn_list()` adds `sums`:
  per-direction state rates (`b0` = from the initiator) of shaped-interface
  connections leaving through a WAN or tunnel (`inet`, matched to their egress
  out-state; local traffic left out), `old`, `portfwd`, `self`, `selfvpn`
  (remote port of an OpenVPN client / WireGuard peer, `scg_vpn_transport_ports`).
  The `?conns` handler takes `scg_unshaped_counters()` (WAN, tunnels, limiters,
  queues per tag) over the same window (`/var/run/scg_unshaped.json`);
  `scg_unshaped_breakdown()`: bypass per interface = `inet` − its queues,
  VPN overhead = transport − tunnel counters, rest = total − parts.
- **Rejected ruleset (issue #50):** `scg_filter_load_error()` = newest pfSense
  notice `filter_load` (text HTML-decoded), unless `/var/run/filter_reload_status`
  is newer and ends with "Done". `scg_filter_reload_sync()` returns the notice
  filed during its reload; `scg_apply()` adds it to the errors, the gateway
  follow refresh logs it. Class Generator and Limiter Live (`getstats.filtererr`)
  show a red box.
- Queue length 1..`SCG_QLIMIT_MAX` (10000, issue #48); history and speed
  test lines are type-checked on read (`scg_ar_long_row`, `scg_st_row`); the
  speed test upload file exists only during a test.
- **Queue length (issue #41):** empty class `qlimit` = `SCG_QLIMIT_CODEL`
  (1000) for CoDel classes, pfSense default (50) for Tail Drop
  (`scg_class_qlimit()`); with 50 slots WF2Q+ weights hardly work at high
  bandwidth.
- **Port forwards on 2.9 (issue #40):** `pfctl -vvss` shows the WAN state of a
  port forward on interface `all`; `scg_conn_list()` maps it to the WAN by the
  address before the forward. `rdr pass` (NAT *Filter rule association: Pass*,
  state rule line `rule: rdr …`) skips all filter rules: never shaped, always
  listed (`rdrpass`), Class Generator lists them (`scg_rdr_pass_rules()`).
- **Follow the default gateway:** `follow` = `SCG_GW_DEFAULT` (`@default`);
  `scg_gw_group_active()` resolves it via `scg_gw_default_active()`
  (defaultgw4 group → active member, gateway not down → it, else the gateway
  of `route -n get default`, else the one flagged default).
- **Base latency per line:** `SCGAutorate::switchLine()` keeps the base
  latency (and timestamp upload base) of every target per line (`gw:<name>`
  in gateway mode, `main` / `fo:<if>` in single mode; memory file key
  `refl_line`). A line without saved values learns them from its first
  samples.
- **Service config re-read:** the long-running service re-reads the config
  with `scg_cfg_reload()` (`config_read_file(true, false)` on 2.7+;
  `parse_config()` does not exist on 2.9) when `config.xml` changes or when
  `/var/run/scg_autorate.reload` is touched (`scg_ar_signal()`: apply,
  remove, `scg_dn_recreate()`); failures are retried, never skipped.
- **Graphs:** download and upload differ by ~20× on asymmetric lines, so
  combined graphs show throughput in % of the Autorate maximum (right axis)
  and latency in ms (left axis); real values in the tooltip.
- **Speed test** measures the raw line from pfSense (not shaped). Throughput
  from the WAN counter after the TCP ramp-up; curl rate stored too. Runs
  only if the default route uses the selected WAN. Cloudflare needs a
  browser user agent and referer for large downloads (else HTTP 403).
- During `install.sh` the old package is removed first; pages answer 503 and
  CLI scripts exit quietly while library files are missing.

## Testing

```
python3 harness/gate.py   # tests/run.sh and tools/i18n_check.py in one go
tests/run.sh              # lint + smoke tests (class schemes, games, Autorate, speed test)
tests/serve.sh            # GUI pages with stubs on http://127.0.0.1:8765/
SCG_LANG=de_DE tests/serve.sh
tools/i18n_check.py       # missing German translations
```

`tests/setup.sh` copies the package into `tests/.work` and rewrites system
paths (`dnctl`, `ping`, `curl`, `route`, `/var/run`, `/var/db`) to the fakes
in `tests/fakes`. `tests/stubs/guiconfig.inc` provides a small pfSense
config (interfaces WAN, LAN, IOT, GUEST, DMZ, VPN) and helper functions.
Playwright with Chromium is useful for screenshots of the pages.

On a real pfSense: `sh install.sh` as root (tcsh: run `sh` first for
`$(…)`), then check Status > Limiter Live and the service with
`/usr/local/etc/rc.d/scg_autorate.sh status`.

## Open items and workflow

- Run `python3 harness/gate.py` before you report work as done, because a change
  only counts as finished when the checks pass. It runs the checks listed in
  `harness/gate.json`. If `harness/FAILED` exists, stop and report it, because
  three attempts in a row have failed and a human has to look.
- Edit rules in `AGENTS.md` and skills in `.agents/skills/`, then run
  `python3 harness/sync.py`, because `CLAUDE.md`, `.claude/skills/` and the
  Stop hooks in `.claude/settings.json` and `.codex/hooks.json` are generated and manual edits there get lost.
- Open items are GitHub issues in this repo. Work on one issue per
  session, because changes stay small and traceable; reference it in commits
  (`Refs #4`) and close it with the last commit (`Fixes #4`) or via
  `gh issue close`. New ideas that come up while working become new issues,
  because they get lost in a conversation.
- Before starting, update the local clone (`git pull`), because others (other
  sessions, the GitHub web UI, pull requests) may have pushed.
- After a change: tests (`tests/run.sh`, `tools/i18n_check.py`), version
  bump, CHANGELOG entry, push to `main`, because every state of `main` should
  be installable and identifiable by its version.
- Releases: publish a GitHub release with tag `v<version>`, because that
  starts the build; the workflow
  `.github/workflows/release.yml` builds in a FreeBSD VM
  (`tools/build_release.sh`) and attaches one package per line of
  `tools/release_targets.txt` (`pfSense-<pfSense version>-pkg-ShaperClassGen.pkg`,
  ABI from `pkg config abi` on that version), the source tarball
  `pfSense-pkg-ShaperClassGen-<version>.tar.gz` and `SHA256SUMS`. A new
  pfSense version = one new line there plus the install text in both READMEs.
- Before changing files: restate the request in one or two sentences, name
  the issue it belongs to, and ask if anything is unclear, because a
  misunderstanding is cheapest to fix at that point. Never guess issue
  numbers, because issues and pull requests share numbers; check
  `gh issue list` and `gh pr list` first.
- A maintainer may keep private notes about their own setup in a sibling
  directory and load them through a git-ignored local instruction file
  (Claude Code: `CLAUDE.local.md`). If such notes are loaded, take them into
  account and keep them up to date as described in their own `AGENTS.md`,
  because they describe the setup the package is primarily tested on. Never
  copy anything from them into this repository, because it is public.
