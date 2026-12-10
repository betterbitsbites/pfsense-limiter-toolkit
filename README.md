# pfSense Limiter Toolkit

English · [Deutsch](README.de.md)

![pfSense Limiter Toolkit: 12.8 ms average ping at 803 Mbit/s download](docs/images/hero.png)

A pfSense package (`pfSense-pkg-ShaperClassGen`, version 0.7.19) for traffic
shaping with **limiters** (dummynet, WF2Q+). It includes:

- **Class Generator**: creates traffic classes as limiter child queues under
  your own limiters, plus floating match rules that sort traffic into them.
- **Autorate**: continuously adapts the limiter bandwidth to the line based on
  latency, so shaping keeps working when the line fluctuates.
- **Limiter Live**: live view of limiters, queues, interfaces and latency.
- **Speedtest**: periodic speed test of the raw line with history graphs.

The GUI is English or German, following the pfSense language setting
(System > General Setup > Language).

## Installation

### Ready-made package (pfSense CE 2.8.1, 2.9.0, 2.9.1)

On pfSense as root:

    pkg-static add https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg

Replace `<version>` with your pfSense version (`2.8.1`, `2.9.0` or `2.9.1`).

To update, remove the old version first (settings are kept):

    pkg-static delete -y pfSense-pkg-ShaperClassGen
    pkg-static add https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg

Each [release](https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases)
has one package per supported pfSense version
(`pfSense-<version>-pkg-ShaperClassGen.pkg`); the package only installs on
the pfSense version it was built for. For other versions, build it on the
box with `install.sh`:

### Build on pfSense (any version)

On pfSense as root (works in the default tcsh shell):

    fetch -o /tmp/plt.tar.gz https://github.com/betterbitsbites/pfsense-limiter-toolkit/archive/refs/heads/main.tar.gz
    cd /tmp && tar xzf plt.tar.gz && cd pfsense-limiter-toolkit-main
    sh install.sh

`install.sh` builds a real package with `pkg create` and installs it with
`pkg add`. To update, run the same commands again; settings are kept.

Uninstall: `sh uninstall.sh` or `pkg delete pfSense-pkg-ShaperClassGen`.
Generated queues and rules stay; click "Remove generated objects" in the GUI
first if you want them gone.

The package does not come from the Netgate repository. After a pfSense
upgrade, run `sh install.sh` again if needed.

## Getting started

1. Create the limiters yourself: Firewall > Traffic Shaper > Limiters, e.g.
   `LimDown` and `LimUp`, scheduler **WF2Q+**, queue management **Tail Drop**.
   Set them somewhat below the real line rate (cable: about 80–85 % of the
   plan, VDSL: about 90 % of the sync rate). Shaping only works while your own
   limiter is the bottleneck.
2. Open Firewall > Shaper Class Generator, enable the interfaces, set a short
   tag and a priority per interface.
3. Pick a class scheme and the matchings, click **Preview**, then
   **Generate / Update**.
4. Reset the firewall states once (Diagnostics > States > Reset States).

Generating again only replaces the package's own objects (marked with `[SCG]`
or `SCG Pipe` in the description). Every change ends up in the config history.

## Class schemes

![Class Generator with the four-class scheme](docs/images/classes.png)

| Scheme | Classes (weight) |
|---|---|
| **4 classes** (default for new installs) | qRealtime 100 (telephony, games, DNS/NTP/ICMP, real-time devices), qInteractive 50 (SSH, RDP, VNC, TeamSpeak), qDefault 20, qBulk 2 (P2P, mail, bulk devices / penalty box) |
| **7 classes** (like the pfSense wizard) | qControl 100 (formerly qACK), qVoIP 100, qGames 60, qOthersHigh 40, qDefault 20, qOthersLow 8, qP2P 3 |

Queue weight = class weight × interface priority factor (high 1.0, medium 0.5,
low 0.2 or your own value), limited to 1–100. When you switch schemes, classes
and application assignments are converted automatically and shown for review.

## What is generated

![Limiter queues per interface and class with weights and live rates](docs/images/queues.png)

- Per enabled interface and limiter, 4 or 7 queues `D_<tag>_<class>` and
  `U_<tag>_<class>`.
- Floating match rules at the **top** of the floating list (before all quick
  rules), direction *in*, destination `!SCG_LOCALNETS`. Existing separators
  are moved along. Order: catch-all → qDefault, then the classes from low to
  high (the last matching match rule wins), then bulk devices / penalty box.
  In pipe = upload queue, out pipe = download queue; the rule description
  shows the pipes, e.g. `SCG Pipe U/D_ILAN_qGames Steam`. The ports of a
  class are collected in port aliases (`SCG_P_<class>_TCP`, `_UDP`, `_TU` for
  both, `_SRC` for source ports; `SCG_P_NOQUIC` = UDP except 443), so each
  interface needs only one rule per class and protocol. Generated aliases say
  *do not delete, used by ShaperClassGen rules* in their description; they are
  rewritten on every *Generate / Update*.
- Alias `SCG_LOCALNETS` (RFC 1918, ULA, link-local, multicast): this traffic
  is never shaped, so inter-VLAN traffic stays free.
- *Options > Shape connections started from the internet (port forwards)*
  (default on): one floating match rule per interface on the interfaces with
  a gateway, direction *in*, destination = the interface's network, In pipe =
  `D_<tag>_qDefault`, Out pipe = `U_<tag>_qDefault`. A port forward bypasses
  the interface rules (it enters on the WAN); the forward is applied before
  the filter, so the rule sees the inside host. Connections started inside
  only meet their existing state on the WAN, never this rule. In the mode
  *Queues per gateway* one rule per limiter pair and interface with that
  pair's queues (`D<n>_/U<n>_`). Gateways that use the same pair (e.g. a WAN
  and the VPN tunnels running over it) share one rule on all their
  interfaces; this applies to the gateway, inbound and probe rules.
- Optional (*Options > Measure latency per interface*): one more floating
  match rule per interface at the end of the generated block, see
  [Latency per interface](#latency-per-interface).
- **Orphaned objects:** if a shaped interface or gateway is deleted in
  pfSense, its generated rules and queues are left behind. The Class
  Generator then shows a panel *Orphaned objects* with the interfaces and
  gateways concerned; *Remove orphaned objects* drops them from the settings
  and updates the generated objects (queue numbers and tracker IDs of
  unchanged rules stay). *Generate / Update* removes them as well. Rules are
  never built for interfaces or gateways that no longer exist, also not when
  the Autorate service updates gateway rules after a failover.

## Recognising games

![Game recognition: vendor ports, game servers and publisher networks](docs/images/games.png)

pf and dummynet can only match addresses, ports and protocols; there is no
application detection like the old Layer7 or today's nDPI for limiters. The
package offers four ways that can be combined:

1. **Real-time devices, UDP only** (recommended): enter consoles, gaming PCs
   and VoIP phones as IP/alias. With "Only UDP traffic", only UDP except port
   443 goes to the real-time class; downloads, updates and stores (TCP or QUIC)
   stay in qDefault.
2. **Game networks by publisher (ASN)**: Valve AS32590, Riot AS6507,
   Blizzard AS57976, Sony Interactive AS33353 and your own AS numbers. Each AS
   becomes a URL table alias `SCG_AS<number>` (refreshed daily; source
   configurable, default `https://asn.ipinfo.app/api/text/list/AS%s`). Only UDP
   except 443 is matched, because Valve, for example, also delivers Steam
   downloads from the same network. Empty lists are detected and skipped.
3. **Current port lists** from vendor documentation: Steam, PlayStation
   Network, Xbox network, Riot Games, Call of Duty, Minecraft (Java TCP
   25565–25600, Bedrock UDP 19132–19133). The old wizard list (games from
   2004–2010) is still available, collapsed.
4. **Your own game servers**: IPs, networks, host names or an alias. All traffic
   to them (TCP and UDP) goes to the game/real-time class, e.g. for Minecraft
   Java. The package creates the alias `SCG_GAMESERVERS`; pfSense re-resolves
   host names regularly.

### Templates (add games and apps yourself)

Games, applications and peer-to-peer entries that are not built in can be
added as **templates**: small JSON files with name, kind, role (class) and
ports. In the Class Generator, *Templates* imports one or several files
(e.g. `Fortnite.json`), lists the imported ones with *Export* and *Remove*,
and *Export all* writes the built-in entries as templates to copy from.
Imported games and peer-to-peer entries are selected right away;
applications get the class of their role. Templates are stored with the
package settings (survive reinstalls, part of the pfSense backup); their ports
go into the same port aliases as the built-in entries. Format and examples:
[`templates/`](templates/).

**Wide port ranges catch other traffic.** Some vendors list large ranges
(e.g. Fortnite: UDP 12000–65000); everything else in that range then gets the
same class. If a real-time queue (e.g. `U1_LAN_qRealtime`) shows several
Mbit/s for a long time in Limiter Live, check which hosts use the range on the
pfSense (`<if>` = real interface name, e.g. `igb1`; adjust the range):

```
pfctl -ss | awk '$1=="<if>" && $2=="udp" && $4=="<-" {n=split($3,a,":"); p=a[n]+0; if (p>=12000 && p<=65000) print}'
```

Each line shows the destination (address:port) and the local host. Calls,
games and remote desktop are fine; large transfers there mean: narrow the
range in the template or select the game only where it is played.

## Autorate

![Autorate settings and service status](docs/images/autorate.png)

Firewall > Traffic Shaper > Autorate adjusts the running limiter bandwidth
(`dnctl pipe N config bw …`); the saved configuration stays untouched.

Autorate is inspired by [cake-autorate](https://github.com/lynxthecat/cake-autorate)
(OpenWrt) by lynxthecat and contributors; this is an independent
implementation for dummynet limiters, no code was taken. The ICMP timestamp
reflector list comes from [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors).

- Pings 2–3 reflectors (default 1.1.1.1, 9.9.9.9, 8.8.8.8) several times per
  second and learns each one's base latency.
- Several samples above the threshold (default +30 ms) mean congestion. A
  loaded direction is lowered to achieved throughput × 0.9.
- If the line delivers far less than the limit (e.g. a disturbed cable
  upstream), no direction reaches 50 % load. If congestion persists for 2 s,
  the most used direction is still lowered, once it reaches 2 % of the limit
  and 0.5 Mbit/s.
- Clean line under load: +2 % per tick up to the maximum. Idle: slowly back to
  the base value. With the learned base (default), Autorate remembers the rate
  that last ran cleanly under load and starts the next transfer there. After
  5 minutes of quiet line (little load, no congestion) the learned base
  returns slowly to the base value (about 30 minutes), so a congestion from
  hours ago does not slow down the next transfer. Alternatively (*When the line
  is quiet, return to*): **Base, quickly** returns to the base within a few
  seconds, like cake-autorate on OpenWrt, or **Limiter bandwidth, quickly**
  to the bandwidth configured in the limiter (within minimum and maximum).
- After a filter reload the service re-applies its value within one tick.
  Stopping or uninstalling restores the configured bandwidth.
- Measuring mode (default on) records latency even when Autorate is off.
- Service: `/usr/local/etc/rc.d/scg_autorate.sh start|stop|restart|status`.

**Backup line (failover).** With a gateway group as default gateway (e.g.
cable as tier 1, LTE/5G as tier 2) the service notices within about 10 s
when the default route moves to the backup WAN. With backup values
(min/base/max per direction) it keeps controlling the same limiters within
the backup line's limits, with its own learned base, so the class weights
keep working on the slower line; without values it pauses control. During
the failover it only pings the echo targets once per second (data cap);
reflectors and latency probes pause. Members of gateway groups count as WAN
in Limiter Live.

**Queues per gateway (several lines at once).** In the Class Generator,
*Shaping mode > Queues per gateway* assigns a download/upload limiter pair to
each gateway (System > Routing) instead of to interfaces. The interface rules
only mark traffic with interface and class (pf tag); on each gateway
interface, floating rules put it into that gateway's class queues
(`D<n>_/U<n>_<tag>_<class>`). The queue follows the line a connection really
leaves through, whether by failover, load balancing or policy routing.
pfSense decides which gateway is used; the toolkit only follows the traffic.
Autorate then runs one process per limiter pair, each with its own
min/base (the maximum is the limiter's bandwidth), learned base, history and
reflector selection, pinging from its own WAN address. Every gateway that
carries traffic is controlled, at the same time. A VPN gateway can follow a
gateway group (OpenVPN client over a failover group) or the default gateway
of pfSense (e.g. WireGuard, whose packets take the default route). Gateways marked
*Limited data volume* are pinged only with the echo targets, once per second,
and not at all while idle. Switching the mode needs one state reset. New
installs start in this mode; existing settings keep theirs.

**VPN tunnels: which setting?** The Class Generator detects how each VPN
gateway's tunnel is carried and shows the recommended setting below the
gateway. New gateways start **not shaped**, so nothing is shaped by accident
(on a fresh install only the WAN of the default route gets limiters); pick
the recommended setting for the tunnels you use. The hint turns yellow only
when a shaped gateway differs from the recommendation:

| Tunnel | Setting in ShaperClassGen |
|---|---|
| OpenVPN client, *Interface* = a gateway group | follow that group |
| OpenVPN client, *Interface* = one WAN | the limiters of that WAN |
| OpenVPN client, *Interface* = any | follow the default gateway of pfSense |
| WireGuard | follow the default gateway of pfSense |
| OpenVPN **server** (e.g. remote access) | usually not shaped; pick the WAN's limiters to shape it |

For OpenVPN with a failover group, set the client's *Interface* to the group
(VPN > OpenVPN > Clients) rather than *any*: pfSense then restarts the client
right after a failover. On *any* the tunnel's packets also follow the default
route, but pfSense does not restart the client, so the tunnel only reconnects
after its keepalive timeout (unless the server accepts the new address).
WireGuard has no interface setting and handles a changed address by itself.

**Ping type ICMP timestamp (per direction).** An echo ping only measures the
round trip, so with congestion Autorate cannot tell which direction is full
and lowers every direction that is at least half loaded. With *ICMP timestamp*
the service sends timestamp requests (ICMP type 13). The reply carries the
reflector's clock time on arrival and departure, which splits the delay into
upload and download. Clocks are not synchronised; the constant offset cancels
out because only the rise over each reflector's idle values counts. Only the
congested direction is lowered, so a full upload no longer cuts the download.

- Reflectors come from [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors)
  (not shipped with the package). The pfSense downloads the list once a week
  (about 15 MB; only the entries of one country are kept in
  `/var/db/scg_ts_candidates.json`).
- Automatic selection: country of the WAN connection from the Cloudflare
  trace (or set by hand), 100 random entries tested three times; the best 12
  are then pinged for 20 s at the real rate (5/s) and only those under 5 %
  loss are kept. The 4 with the lowest, stable ping time are used,
  preferably from different networks.
  Reflectors that stop answering are replaced by spares; the selection is
  renewed daily. Result in `/var/db/scg_ts_reflectors.json`; run by hand with
  `php -f /usr/local/pkg/shaperclassgen_autorate.php select`.
- Fixed reflectors can be entered instead.
- The echo targets stay in use: as fallback when no reflector answers, and as
  the reference for the latency per interface (those probes stay echo pings).
- Needs the PHP sockets extension (raw socket, standard on pfSense); without
  it the service falls back to echo.
- Diagnosis: `php -f /usr/local/pkg/shaperclassgen_autorate.php probe <ip> ts`
  pings one host with the service's pinger in its own process (also `echo`,
  count and interval in ms as further arguments).

Use **Tail Drop** on the limiters themselves; CoDel on the child queues is
fine and recommended. Autorate only touches the limiters.

## Limiter Live

![Limiter Live: latency band and Autorate state](docs/images/live.png)

Status > Limiter Live shows all limiters and child queues live (rate, share of
the limiter, packets/s, drops, flows), interfaces grouped WAN → VPN → shaped →
not shaped, a class matrix per interface (with the configured priority, updated live, and a *not applied* hint while saved priorities or weights have not been generated yet), the latency of the last 120 s and the
Autorate state. The service keeps the last 5 minutes of latency, limit and throughput, so the graphs are complete as soon as you open the page. A combined graph (marked *test*) shows latency and both directions over these 5 minutes in one chart: latency in ms on the left axis, throughput and limit in % of the Autorate maximum on the right, real values on hover. A second combined graph shows the history over 1–48 hours (selectable, only for this graph) from per-minute values the service stores in `/var/db/scg_autorate_history.jsonl` (48 h, lost on reboot if /var is a RAM disk); speed test periods are shaded. It works with any limiters, also without the generator. Each queue bar has a tick at the queue's fair share, i.e. what it can get if it wants more (marked *test*; computed like WF2Q+ shares the limiter: queues that use less than their share and do not drop leave the rest to the others by weight): red = drops now, orange = at or above the share, green = below. Every panel has a *Show* checkbox in its heading; hidden panels shrink to the heading (remembered per browser).

For stable values `net.inet.ip.dummynet.expire=0` is needed; the page offers a
button that sets it immediately and as a system tunable.

### Connections and states

- Interfaces with policy routing (e.g. a VLAN that only goes out through
  VPN tunnels) show **via …** with the share of each gateway; VPN tunnel rows
  show which interfaces they **carry**.
- **Reset states** next to each interface in the Interfaces panel ends all
  connections of that interface; programs reconnect through the current
  queues (useful after "Generate / Update"). On a VPN tunnel it ends the
  connections through the tunnel (and their inside states); the tunnel itself
  stays up.
- **Connections that may bypass the limiters** lists, sorted by rate, the
  connections of shaped interfaces that started before the last
  "Generate / Update", connections started from the internet (port
  forwards) that are not shaped (option off, target interface not shaped, or
  started before the inbound rules) and connections of pfSense itself, each
  with a **Kill** button. pf does not show which queue a connection uses,
  so these are candidates. The buttons (and "Reset states", the expire fix
  and re-creating limiters) also need the privilege for Firewall > Shaper
  Class Generator; the Limiter Live privilege alone only shows.

### Latency per interface

Shows whether interfaces with a higher weight really get a lower latency
under load. The normal latency measurement runs from pfSense itself and never
passes a limiter, so it only shows the line. With *Class Generator > Options >
Measure latency per interface* enabled and applied:

- Every shaped interface gets its own DSCP value (DSCP pool 2, `xxxx11`,
  reserved for local use; at most 16 interfaces) and one floating match rule:
  interfaces with a gateway, direction *out*, ICMP echo request from *This
  firewall (self)* with that DSCP value → `U_<tag>_<class>` /
  `D_<tag>_<class>`.
- The queue is selectable next to the option. Default is the interactive
  class (qInteractive, or qOthersHigh with 7 classes): the comparison is meant
  to show how well the shaper protects prioritized traffic. Choose the
  real-time class for the best case or qDefault for what ordinary traffic
  gets. On a scheme switch the choice is converted with the other classes.
- The Autorate service (also in measure-only mode) pings the Autorate ping
  targets about 5 times per second per interface with that DSCP value and its
  own ICMP ID, so pf creates a separate state that runs through the
  selected queue of the interface. The ID changes every 5 minutes and after
  configuration changes, so a state created before the rule existed does not
  stay. Load: a few kbit/s per interface. Paused during speed tests.
- Limiter Live shows one row per interface, sorted by weight, plus a WAN
  reference row (same targets, no queue): average and P95 of the last 10 s,
  *queue delay* = interface latency minus WAN reference (red above 25 ms),
  and a 2-minute sparkline.
- With *Queues per gateway* every gateway has its own probe rules (its own
  queues `U<n>_/D<n>_<tag>_<class>`), and every gateway's Autorate process
  pings from its own address, through its own queues, against its own
  reference. Limiter Live shows one section per gateway: the gateway with the
  default route lists all interfaces, the others only interfaces with traffic
  through their queues in the last 5 minutes (and only those are pinged
  there). Gateways with *Limited data volume* are not probed.

## Speedtest

![Speedtest history: download, upload and latency under load](docs/images/speed.png)

Status > Speedtest measures the raw line from pfSense itself, by default every
30 minutes (at minute 7/37):

- Download and upload with curl against speed.cloudflare.com, 4 parallel
  connections, 10 s each. Throughput comes from the WAN counter after the TCP
  ramp-up; the curl rate of the test connections alone is stored as well.
- Ping idle, during download and during upload (average, P95, loss) – shows
  the bufferbloat of the line.
- Runs only if the default route goes through the selected WAN; via a backup
  line (LTE/5G) the test is skipped and marked.
- Autorate pauses during the test.
- A manual test can run **exclusive**: all limiters are throttled to a few
  kbit/s for about 30 s, so the test has the line to itself. Running
  downloads and calls pause or may drop; traffic that does not pass a limiter
  is not affected. Scheduled tests are never exclusive.
- Graphs for 24 h to 1 year, table of the latest results and an estimate of the
  data volume. **Mind the volume**: at about 1 Gbit/s and every 30 minutes, it
  is about 1 GB per test and well over 1 TB per month.
- History in `/var/db/scg_speedtest.jsonl` (lost on reboot if /var is a RAM
  disk). Manual run: `php -f /usr/local/pkg/shaperclassgen_speedtest.php manual`.

## Limitations

- Limiters cannot separate pure TCP ACKs (only ALTQ can); qControl therefore
  holds DNS, DoT, NTP and ICMP.
- WF2Q+ shares by weight; it is not strict priority like PRIQ.
- Connections started from the internet (port forwards) always go to the
  qDefault class of the target interface; the class rules only see
  connections started inside.
- Do not set in/out pipes on your own pass rules of the shaped interfaces,
  otherwise they override the classes.
- Add your own public IPv6 prefixes to the local networks, otherwise inter-VLAN
  IPv6 is shaped too.
- **CoDel and changes during operation:** the kernel refuses to set AQM on a
  queue once its limiter has carried traffic, and logs
  `config_aqm Unable to configure flowset, flowset busy!`. A queue that is
  changed while the box is running therefore loses CoDel and runs as tail drop
  with its full queue length (much higher latency under load). The Class
  Generator re-creates the affected limiters after *Generate / Update*;
  Limiter Live shows a warning with a *Re-create limiters* button when queues
  are without AQM (also after changes in *Firewall > Traffic Shaper >
  Limiters*). `dnctl queue show` shows the state at the end of each queue line:
  `AQM CoDel …` = active, `droptail` = no AQM, nothing = configured but not
  active. Reloading unchanged queues (rule or alias changes, *Filter Reload*)
  also logs the message but keeps CoDel.

## License

Apache License 2.0, see [LICENSE](LICENSE). Matching lists derived from
`traffic_shaper_wizard_multi_all.inc` (pfSense, Apache License 2.0).
