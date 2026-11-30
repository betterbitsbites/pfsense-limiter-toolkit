# 0.7.0 – Queues per gateway (design and contracts)

Issue #20. Branch `v0.7.0`. This file is the contract between the parts that
are built in parallel; change it only together with all parts.

## Goal

The class queues follow the line a connection actually leaves through. The
user assigns limiters to gateways; the Class Generator only marks traffic with
interface and class; each gateway interface puts marked traffic into the queues
of its limiters. Works for failover and load balancing without regenerating
rules when the active gateway changes.

Verified on a real box (pfSense CE 2.9.1): a `match in` rule with `tag X` on a
LAN-side interface and a `match out on <WAN> tagged X` rule with that WAN's
limiters → the WAN's limiters carry the traffic, through NAT, and the replies
(download) are shaped by the out state.

## Settings (base64 JSON, `scg_load_settings()`)

```
'mode' => 'single' | 'gateway'          // default 'single' (behaviour as before)
'gw'   => array(<gateway name> => array(
            'down'   => <limiter name> | '',
            'up'     => <limiter name> | '',
            'cap'    => bool,             // limited data volume
            'follow' => '' | <gateway group name>  // VPN only, see below
          ))
'vlans'[] keeps 'if', 'enable', 'tag', 'factor'; 'down'/'up' only used in 'single'
'autorate'['gw'] => array(<gateway name> => array(
            'enable' => bool,
            'down' => array('min', 'base', 'max'),   // Mbit/s strings like today
            'up'   => array('min', 'base', 'max')))
```

## Shared helpers (`shaperclassgen.inc`, already on the branch)

| Function | Returns |
|---|---|
| `scg_gateways()` | name => `name, if, real, descr, ipproto, kind (wan/vpn), default` |
| `scg_gateway_groups()` | group => (gateway => tier), sorted by tier |
| `scg_gw_status()` | gateway => `online` / `down` / `unknown` |
| `scg_gw_group_active($group, $status = null)` | lowest tier that is not down, or null |
| `scg_gw_pairs($s)` | pair number (1..) => `down, up, gws[]`; equal limiters = one pair; `follow` gateways have no own pair |
| `scg_gw_pair_of($s, $gw, $active = null)` | pair number of a gateway; `follow` → pair of the active group member |
| `scg_gw_cap($s, $gw)` | data cap flag |
| `scg_qname_gw($dir, $n, $tag, $cls)` | `D<n>_<tag>_<cls>` / `U<n>_<tag>_<cls>` (≤ 32 chars, tag ≤ 10) |
| `scg_pftag($tag, $cls)` | `SCG_<tag>_<cls>` |
| `scg_tag_suggest($descr)` | upper-case letters/digits of the interface name, max. 10 |

Test stubs: `return_gateways_array()` reads `$config['gateways']['gateway_item']`,
`return_gateways_status()` reads `$GLOBALS['FAKE_GWSTATUS']`. Tests set these
themselves and unset them afterwards (see `tests/php/gwfound_test.php`).

## Part A – rules and queues (`shaperclassgen.inc`)

In mode `gateway`:

- **Interface rules:** the same match rules as today (classes, apps, games …),
  but instead of `dnpipe`/`pdnpipe` they set `'tag' => scg_pftag(tag, class)`.
  Description format stays `SCG Pipe U/D_<tag>_<class> …` (marker).
- **Queues:** for every pair n, every enabled interface and every class:
  `D<n>_…` under the pair's download limiter, `U<n>_…` under its upload limiter,
  weights as today, description `[SCG] <tag> <class> Download/Upload`.
- **Gateway rules:** for every gateway with a pair (fixed, or `follow` resolved
  to the pair of the active group member at generation time), every interface
  tag and class: floating `match`, direction `out`, interface = gateway
  interface, `tagged` = `scg_pftag(...)`, `dnpipe` = `U<n>_…`,
  `pdnpipe` = `D<n>_…`, description `SCG Gate <gateway> <tag>_<class>`
  (≤ 52 chars, marker for removal).
- All generated rules stay at the top of the floating list (existing rule).
- **Latency probes** (`latprobe`): one probe rule per gateway interface with
  the queues of that gateway's pair; `scg_latprobe_channels()` must accept
  `U<n>_<tag>_<class>` as well as `U_<tag>_<class>`.
- **Follow:** store the pair used for each `follow` gateway at apply time in
  `/var/db/scg_gw_follow.json` (gateway => pair). Provide
  `scg_gw_follow_refresh()`: if the active member of a followed group changed,
  rewrite only the gateway rules of those VPN gateways, reload the filter,
  reset the states of the tunnel interface, update the file; returns the list
  of changed gateways. Called by the Autorate service (part C).
- **Prefill:** `scg_gw_prefill($s)` returns a `gw` array for the first switch
  to `gateway`: the default gateway (or the WAN Autorate measures) gets the
  limiters most interfaces use today; other gateways empty.
- Switching `single` ↔ `gateway`: old generated queues/rules are replaced
  (marked objects only), message "reset states".
- Mode `single`: unchanged.

## Part B – Class Generator page (`firewall_shaper_classgen.php`)

- Panel **Shaping mode**: radio `single` / `gateway` (label "Queues per
  gateway", badge "test").
- Panel **Limiters per gateway** (only in `gateway`): one row per
  `scg_gateways()` entry: gateway, interface, type label (WAN/VPN), download
  and upload limiter (select from `scg_pipes()`, "– not shaped –"), checkbox
  "Limited data volume" (WAN only), status (online/down, active member of its
  groups). VPN rows have an extra choice "follows the WAN of the tunnel
  (<group>)" for every gateway group; then the limiter selects are replaced by
  the text "now: <down> / <up>". Below: list of gateway groups with tiers and
  active member.
- Interface table: in `gateway` mode no limiter columns ("by gateway"); tag
  prefilled with `scg_tag_suggest()` when empty, still editable; WAN members of
  gateway groups are not offered.
- Validation `scg_validate_gw($s, &$errors)` (append to `shaperclassgen.inc`
  in its own section "Part B"): both limiters or none; a limiter may not be
  download and upload at once; `follow` only on VPN gateways and only to an
  existing group; in `gateway` mode at least one gateway with limiters; tags
  unique, `[A-Za-z0-9]{1,10}`.
- On the first switch to `gateway` prefill with `scg_gw_prefill()` (part A;
  if missing at build time, leave empty).

## Part C – Autorate (`shaperclassgen_autorate.inc`, `firewall_shaper_autorate.php`)

In mode `gateway`:

- **Profiles:** `autorate['gw'][<gateway>]` per gateway that owns a pair (not
  `follow`). The Autorate page shows a table "Autorate per gateway" (gateway,
  limiters, on, download min/base/max, upload min/base/max, ping method text);
  it replaces the "Backup line (failover)" panel in this mode.
- **Active gateway:** the gateway whose interface carries the default route,
  or the active member of the default gateway group (`scg_gw_status()` /
  `scg_gw_group_active()`). Only the active gateway's pair is controlled; the
  others keep their configured bandwidth. Switching = like `setFailover` today
  (fresh measurement, own learned base per gateway: memory file
  `learned_gw` => gateway => dir => kbit).
- **Data cap** (`scg_gw_cap`): echo targets only, 1/s; no reflectors, no
  latency probes, no reflector selection; pings sleep while the line is idle
  (both directions < 2 % and < 0.5 Mbit/s for 30 s) and resume as soon as
  throughput rises above that. Without cap: the global ping settings.
- **Reflector selection per gateway:** selection file
  `/var/db/scg_ts_reflectors_<gateway>.json`; only for the active gateway
  without cap; never over another gateway.
- **Follow:** every 5 s, if a followed group's active member changed, call
  `scg_gw_follow_refresh()` (part A; skip if the function does not exist).
- Status JSON additions: `gwmode` (bool), `gwactive` (gateway name),
  `gwpair` (pair number), `gwcap` (bool), `sleeping` (bool), and per profile
  the learned base.
- Mode `single`: unchanged (including 0.6.25 failover/backup values).

## Part D – Limiter Live (`status_limiters_live.php`)

In mode `gateway`:

- `scg_live_cfg()`: DOWNPIPES/UPPIPES = all pair limiters; per limiter the
  gateway names and whether it is the active pair (from the Autorate status
  `gwactive`/`gwpair`, else `scg_gw_pair_of` of the default gateway).
- Limiter panels: gateway names in the heading, label "active" / "standby".
- "Classes per interface": queue names `D<n>_<tag>_<class>` count for the tag
  and class (sum over pairs); `D_<tag>_<class>` keeps working for `single`.
- Interfaces panel totals: "of which via limiters" sums all pairs.
- Autorate panel: active gateway, data cap and "pings sleeping" labels.
- Latency per interface: works with both queue name formats.

## Rules for all parts

- English source texts through `scg_t()` / `t()`, German in `scg_dict_de()`;
  run `tools/i18n_check.py`.
- No names, addresses or values from a particular network in code, docs, tests.
- Tests in `tests/php/<part>_*_test.php`; `tests/run.sh` must pass.
- Do not touch `CHANGELOG.md`, version numbers, READMEs (done when merging).

---

# Several active gateways at once (Issue #22, parts E–G)

The toolkit does not decide which gateway is used – pfSense does (routing,
gateway groups, policy rules). The queues already follow the traffic (gateway
rules). Autorate now follows too: **every gateway with its own limiter pair
and Autorate switched on is controlled by its own process**, whenever that
gateway is online or carries traffic. No "active / standby", no switching.
Mode `single` (including the 0.6.25 failover) stays as it is.

## Shared helpers (`shaperclassgen_autorate.inc`, already on the branch)

| Function | Returns |
|---|---|
| `scg_ar_gw_controllers($a, $s = null)` | gateway => profile (as `scg_ar_gw_profiles`) + `gws` (all gateways of the pair); one per pair whose profile is on and has valid values; shared pair → first enabled gateway of the pair |
| `scg_ar_gw_path($file, $gw)` | file per gateway: `/var/run/scg_autorate_<gw>.json` etc.; `$gw` null → the shared file |
| `scg_ar_status($gw = null)` | status of one gateway process, or (null) the main status file |
| `scg_ar_long_read($since, $gw = null)`, `scg_ar_long_series($hours, $gw = null)`, `scg_ar_long_prune($gw = null)` | minute history per gateway (`/var/db/scg_autorate_history_<gw>.jsonl`) |
| `scg_ts_spawn_select($gw = null)` | runs `shaperclassgen_autorate.php select gw <name>` in the background |

## Status format

Per gateway process: `scg_ar_gw_path(SCG_AR_STATUS, <gw>)`, written every
second, same keys as today's `status()` plus:

```
'gw'       => <gateway name>            // also in 'gwactive' (compat)
'gws'      => array(<gateway names of the pair>)
'gwpair'   => <pair number>
'gwstate'  => 'control'   // carries traffic (scg_ar_cap_idle false), online or not
            | 'idle'      // online, no traffic: controller keeps running, pings continue, limits decay to base
            | 'sleeping'  // data cap + idle: no pings
            | 'down'      // not online and no traffic (or no IPv4 address on the interface): limits held at base
            | 'paused'    // speed test
                          // the state is a label; the controller runs in every state
                          // (in 'down' it only holds the limits at the base)
'gwonline' => bool        // scg_gw_status() not down
'bind'     => <IPv4 address the pings are sent from> | null
'primary'  => bool        // its interface carries the default route
```

Main file `SCG_AR_STATUS` in mode `gateway`, written by the parent process
every second: a copy of the **primary** gateway's status (so pages that read
top-level keys keep working; latency per interface lives there), plus

```
'multi'   => true
'primary' => <gateway name> | null
'gws'     => array(<gateway> => <full status of that process>)   // ordered by pair number
'pid'     => <pid of the parent process>
```

`gws` and `primary` are **overwritten** (in a process's own status they are a
list of names and a bool). Processes without a fresh status (< 5 s) are left
out of `gws`; if the primary's status is missing, the top level is the first
available process and `primary` is null. Each process status also carries
`ppid` (pid of the parent). Built by `scg_ar_multi_status($stats, $primary, $pid)`.

## Part E – service (`shaperclassgen_autorate.inc`, `shaperclassgen_autorate.php`, rc script)

- `run` in mode `gateway` = **parent**: starts one child per
  `scg_ar_gw_controllers()` entry with `proc_open('/usr/local/bin/php -f
  …/shaperclassgen_autorate.php gw <name> <parent pid>')`; restarts a child
  that exits (5 s later); stops/starts children when the controller list
  changes (config reload as today); calls `scg_gw_follow_refresh()` every 5 s;
  writes the main status (above). On SIGTERM/exit: terminate the children,
  restore all pair limiters (`scg_ar_restore`). Children exit by themselves
  when the parent is gone (check every 5 s).
- **Child** `gw <name> <ppid>`: today's loop, fixed to one gateway
  (`setGateway` once, no switching code). Own files via `scg_ar_gw_path`:
  status, memory (`SCG_AR_BASELINE`), minute history (`SCG_AR_LONG`). Memory
  migration: no own file yet → take `learned_gw[<name>]` and
  `refl_line['gw:<name>']` from the shared memory file.
- **Pings per gateway:** the raw socket is bound (`socket_bind`) to the
  IPv4 address of the gateway's interface (re-read every 30 s; rebind on
  change; no address → state `down`, no pings). pfSense sends traffic from a
  WAN address out of that WAN (`route-to` rule "let out anything from
  firewall host itself"). The pinger ignores replies whose destination is not
  the bound address, and uses a base ICMP ID aligned to 64 per process
  (`(pid * 64) & 0xffff`) so processes never share IDs. `SCGPingerProc`
  fallback: `ping -S <address>`.
- **Throughput:** sum of the interface counters of all gateways in `gws`.
- **State** (`gwstate`, see above, `scg_ar_gw_state()`): `control` when the
  gateway carries traffic (above the cap idle threshold, `scg_ar_cap_idle`
  false), whether pfSense reports it online or not; `idle` when online without
  traffic. `down` = not online and idle: limits held at base (dir state
  `gw_down`), pings 1/s echo only. Data cap as before (echo 1/s, sleep while
  idle). "Online" = any gateway of the pair not reported down
  (`scg_ar_gw_online`).
- **Latency per interface** (`latprobe`): only the child whose interface
  carries the default route (`primary`, checked every 5 s) sends probes.
- **Reflector selection** per gateway: `select gw <name>` binds its test
  pings to that gateway's address; skipped for data-cap gateways and when the
  gateway is down; no longer depends on the default route in mode `gateway`.
  The child spawns it with `scg_ts_spawn_select(<name>)`. The lock may stay
  global (one selection at a time).
- Speed test pause (`SCG_AR_PAUSE`) applies to all children.
- `scg_ar_gw_active()` stays only for "primary"; remove the switching code
  (`$gw_switch`, `$gw_cand` …) from the loop.
- Tests: `tests/php/multi_*_test.php` (controllers, path helper, state
  decision, pinger ID/destination filter, memory migration, parent status
  merge as pure functions).

## Part F – Autorate page (`firewall_shaper_autorate.php`)

- Table "Autorate per gateway": the "active / standby" label becomes the
  state of that gateway's process from `scg_ar_status()['gws'][<gw>]`:
  `control` green "controlling", `idle` grey "idle", `sleeping` "pings
  sleeping", `down` red "gateway down", `paused` "paused", no process
  (Autorate off for it, or service stopped) "off". Show current limits
  (shaper down/up in Mbit/s) and learned base next to it.
- Status line on top: "Queues per gateway: N gateways controlled" instead of
  "Active gateway: X".
- Reflector selection panel: one block per gateway without data cap (from
  `scg_ts_selection(<gw>)`), each with its own "Select reflectors now"
  button (POST `ts_select_gw=<gw>` → `scg_ts_spawn_select(<gw>)`).
- Help text: every gateway with its own limiters and Autorate on is
  controlled whenever it is online or carries traffic.
- Tests: `tests/php/multi_page_test.php` with a fake main status file.

## Part G – Limiter Live (`status_limiters_live.php`)

- `scg_live_cfg()`: per pair `active` = state of its gateway process is
  `control` (from `gws`); label "controlling" / "idle" / "down" /
  "pings sleeping" instead of "active" / "standby"; several pairs can be
  active at once.
- Autorate panel: one row/block per gateway in `gws` (state, limits,
  achieved, latency, cuts count); without `multi` as today.
- Graphs (5-min combined graph, latency): a gateway selector (default
  `primary`), data from `gws[<gw>]` (`hist`, `rhist`, `refl` …).
- Long history: `?longhist&hours=&gw=` → `scg_ar_long_series($hours, $gw)`;
  the selector also switches the long graph.
- Latency per interface panel keeps using the top-level keys (primary).
- Tests: `tests/php/multi_live_test.php` with a fake main status file.

## Rules for parts E–G

Same as above (texts through `scg_t`/`t`, German in `scg_dict_de`,
`tools/i18n_check.py`, no network-specific values, `tests/run.sh` green, do
not touch CHANGELOG, versions, READMEs, CLAUDE.md).
