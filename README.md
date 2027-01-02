# pfSense Limiter Toolkit

English · [Deutsch](README.de.md)

![pfSense Limiter Toolkit: 12.8 ms average ping at 803 Mbit/s download](docs/images/hero.png)

A pfSense package (`pfSense-pkg-ShaperClassGen`, version 0.7.29) for traffic
shaping with **limiters** (dummynet, WF2Q+):

- **Class Generator**: traffic classes as limiter child queues plus floating
  match rules that sort traffic into them.
- **Autorate**: adapts the limiter bandwidth to the line based on latency.
- **Limiter Live**: live view of limiters, queues, interfaces and latency.
- **Speedtest**: periodic speed test of the raw line with history.

The GUI follows the pfSense language (English or German).

## Installation

On pfSense as root, with a ready-made package (pfSense CE 2.8.1, 2.9.0, 2.9.1, 2.9.2):

    pkg-static delete -y pfSense-pkg-ShaperClassGen
    fetch -o /tmp/scg.pkg https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg
    pkg-static add /tmp/scg.pkg

Replace `<version>` with your pfSense version. The first line is only needed
for updates; settings are kept.
The package is downloaded with `fetch` first: on pfSense 2.9.2 `pkg-static add`
cannot verify the certificate of GitHub's download server.

Other pfSense versions: build the package on the box (works in tcsh):

    fetch -o /tmp/plt.tar.gz https://github.com/betterbitsbites/pfsense-limiter-toolkit/archive/refs/heads/main.tar.gz
    cd /tmp && tar xzf plt.tar.gz && cd pfsense-limiter-toolkit-main
    sh install.sh

Uninstall: `pkg delete pfSense-pkg-ShaperClassGen`. Click *Remove generated
objects* in the Class Generator first if the queues and rules should go too.

## Getting started

1. Create your limiters (Firewall > Traffic Shaper > Limiters), one for
   download and one for upload per WAN, scheduler **WF2Q+**, queue management
   **Tail Drop**, somewhat below the real line rate (cable about 80–85 %, VDSL
   about 90 %). Shaping only works while your limiter is the bottleneck.
2. Firewall > Shaper Class Generator: assign the limiters to your gateways,
   enable the interfaces, give each a short tag and a priority.
3. Pick a class scheme and what to match, then **Preview** and
   **Generate / Update**.
4. Reset the states once (Diagnostics > States > Reset States). Later
   changes that remove queues or give queues new numbers (pfSense numbers them
   in config order, so a new interface shifts the ones behind it) show a
   **Reset states** button: existing connections keep their old queue number.

Only the package's own objects are ever replaced or removed (marked `[SCG]` or
`SCG Pipe` in the description).

## Classes

![Class Generator with the four-class scheme](docs/images/classes.png)

| Scheme | Classes (weight) |
|---|---|
| **4 classes** (default) | qRealtime 100 (calls, games, DNS/NTP/ICMP, real-time devices), qInteractive 50 (SSH, RDP, TeamSpeak), qDefault 20, qBulk 2 (P2P, mail, bulk devices) |
| **7 classes** | qControl 100, qVoIP 100, qGames 60, qOthersHigh 40, qDefault 20, qOthersLow 8, qP2P 3 |

Queue weight = class weight × interface priority (high 1.0, medium 0.5,
low 0.2 or your own value).

## What is generated

![Limiter queues per interface and class with weights and live rates](docs/images/queues.png)

- **Queues** `D<n>_<tag>_<class>` (download) and `U<n>_<tag>_<class>` (upload)
  under each limiter pair.
- **Floating match rules** at the top of the floating list. The interface
  rules mark traffic with interface and class; on each gateway interface a
  rule puts it into that gateway's queues. So the queue follows the line a
  connection really uses (failover, load balancing, policy routing). Ports of
  a class are collected in port aliases `SCG_P_…`.
- **Local traffic** (`SCG_LOCALNETS`: RFC 1918, ULA, link-local, multicast) is
  never shaped.
- **Connections from the internet** (port forwards, option, default on) go to
  qDefault of the target interface. Port forwards with *Filter rule
  association: Pass* skip all filter rules and stay unshaped; the Class
  Generator lists them. The same holds for ports that programs open through
  UPnP IGD & PCP: the Class Generator warns when the service is on, and Limiter
  Live marks these connections as *UPnP/PCP mapping*. To keep a host shaped,
  deny it in the UPnP ACL entries.
- **Orphaned objects:** when a shaped interface or gateway is deleted in
  pfSense, the Class Generator offers *Remove orphaned objects*.

*Shaping mode > One limiter pair for all interfaces* is the simpler
alternative for a single WAN (queues `D_<tag>_<class>` / `U_<tag>_<class>`).

**VPN tunnels:** new gateways start *not shaped*. Below each VPN gateway the
page recommends a setting:

| Tunnel | Setting |
|---|---|
| OpenVPN client over a gateway group | follow that group |
| OpenVPN client on one WAN | that WAN's limiters |
| OpenVPN client on *any*, WireGuard | follow the default gateway |
| OpenVPN server | usually not shaped |

## Recognising games

![Game recognition: vendor ports, game servers and publisher networks](docs/images/games.png)

pf only sees addresses, ports and protocols, so there are four ways, combinable:

1. **Real-time devices, UDP only** (recommended): consoles, gaming PCs, phones;
   only UDP except 443 goes to the real-time class, downloads stay normal.
2. **Publisher networks by AS number** (Valve, Riot, Blizzard, Sony, your own)
   as URL table aliases, UDP except 443.
3. **Vendor port lists** (Steam, PlayStation, Xbox, Riot, Call of Duty,
   Minecraft).
4. **Your own game servers** (IPs, networks, host names, alias): all traffic.

**Templates** add games, apps and P2P entries as small JSON files
(*Templates* in the Class Generator: import, export, remove). Format and
examples: [`templates/`](templates/). Wide port ranges catch other traffic
too; to see who uses a UDP range on an interface (`<if>` e.g. `igb1`):

```
pfctl -ss | awk '$1=="<if>" && $2=="udp" && $4=="<-" {n=split($3,a,":"); p=a[n]+0; if (p>=12000 && p<=65000) print}'
```

## Autorate

![Autorate settings and service status](docs/images/autorate.png)

Firewall > Traffic Shaper > Autorate adjusts the running limiter bandwidth;
the saved configuration is not changed.

- Pings reflectors several times per second. Latency above the threshold
  (default +30 ms) means congestion: the loaded direction is lowered.
  Clean line under load: +2 % per tick up to the maximum.
- **ICMP timestamp** (recommended) measures upload and download delay
  separately, so only the congested direction is lowered. Reflectors are
  selected automatically from
  [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors)
  for your country.
- When the line is quiet the limit returns to the learned base, the base or
  the limiter bandwidth (selectable).
- If no ping target answers for 5 s (e.g. ICMP blocked), Autorate cannot
  measure: limits go to that quiet-line value and are not raised under load
  until answers return (log entry, label in Limiter Live).
- One process per gateway with its own values and history. Gateways marked
  *Limited data volume* are pinged rarely and not at all while idle.
- Service: `/usr/local/etc/rc.d/scg_autorate.sh start|stop|restart|status`.
  Stopping restores the configured bandwidth.

Inspired by [cake-autorate](https://github.com/lynxthecat/cake-autorate)
(lynxthecat); independent implementation, no code taken.

## Limiter Live

![Limiter Live: latency band and Autorate state](docs/images/live.png)

Status > Limiter Live shows limiters, queues (rate, share, drops, fair share),
interfaces (WAN → VPN → shaped → not shaped), a class matrix, latency and the
Autorate state, with graphs over 5 minutes and 1–48 hours.

- **Latency per interface** (option in the Class Generator): pfSense pings
  through each interface's queue, so you see whether higher weights get lower
  latency under load.
- **Reset states** per interface and **Kill** for connections that may bypass
  the limiters (started before the last *Generate / Update*). These buttons
  need the Class Generator privilege.
- **"Not shaped" split into its parts:** connections of shaped interfaces that
  did not pass their queues (shown at the interface, with *Reset states*), port
  forwards, VPN tunnel overhead, pfSense itself and the rest. Measured from the
  pf state counters over the same window as the queue counters.
- If pf rejects the firewall rules (syntax error, from the toolkit or any
  other rule), *Generate / Update* reports it, and the Class Generator and
  Limiter Live show a red box until a later reload succeeds: the firewall
  then still runs the previous rules.
- Needs `net.inet.ip.dummynet.expire=0`; the page sets it with one click.

## Speedtest

![Speedtest history: download, upload and latency under load](docs/images/speed.png)

Status > Speedtest measures the raw line from pfSense (curl against
speed.cloudflare.com), by default every 30 minutes: download, upload and ping
idle and under load. Autorate pauses during the test. A manual test can run
*exclusive* (all limiters throttled for about 30 s). **Mind the data volume**:
at 1 Gbit/s about 1 GB per test.

## Limitations

- Limiters cannot separate TCP ACKs (only ALTQ can); the top class holds DNS,
  NTP and ICMP instead.
- WF2Q+ shares by weight; it is not strict priority.
- Do not set pipes on your own pass rules of shaped interfaces.
- Add your public IPv6 prefixes to the local networks, otherwise inter-VLAN
  IPv6 is shaped.
- CoDel on a queue is lost when pfSense reloads its limiter while it carries
  traffic (kernel limitation, console message `config_aqm … flowset busy`),
  for example during gateway events. The Class Generator re-creates the
  affected limiters after *Generate / Update*, the Autorate service repairs
  them within about a minute (*Repair CoDel automatically*, on by default;
  needs Autorate or the latency measurement on), and Limiter Live warns and
  offers *Re-create limiters*.

## License

Apache License 2.0, see [LICENSE](LICENSE). Matching lists derived from
`traffic_shaper_wizard_multi_all.inc` (pfSense, Apache License 2.0).
