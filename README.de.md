# pfSense Limiter Toolkit

[English](README.md) · Deutsch

![pfSense Limiter Toolkit: 12,8 ms Ping im Mittel bei 803 Mbit/s Download](docs/images/hero.png)

Ein pfSense-Paket (`pfSense-pkg-ShaperClassGen`, Version 0.7.29) für Traffic
Shaping mit **Limitern** (dummynet, WF2Q+):

- **Klassen-Generator**: Verkehrsklassen als Child-Queues der Limiter plus
  Floating-Match-Regeln, die den Verkehr einsortieren.
- **Autorate**: passt die Limiter-Bandbreite anhand der Latenz an die Leitung an.
- **Limiter Live**: Live-Ansicht von Limitern, Queues, Interfaces und Latenz.
- **Speedtest**: regelmäßige Messung der rohen Leitung mit Verlauf.

Die Oberfläche folgt der Sprache der pfSense (Englisch oder Deutsch).

## Installation

Auf der pfSense als root, mit fertigem Paket (pfSense CE 2.8.1, 2.9.0, 2.9.1, 2.9.2):

    pkg-static delete -y pfSense-pkg-ShaperClassGen
    fetch -o /tmp/scg.pkg https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg
    pkg-static add /tmp/scg.pkg

`<version>` durch die pfSense-Version ersetzen. Die erste Zeile braucht es nur
beim Update; Einstellungen bleiben erhalten.
Das Paket wird zuerst mit `fetch` geladen: Auf pfSense 2.9.2 kann `pkg-static add`
das Zertifikat des GitHub-Downloadservers nicht prüfen.

Andere pfSense-Versionen: Paket auf der pfSense bauen (geht in tcsh):

    fetch -o /tmp/plt.tar.gz https://github.com/betterbitsbites/pfsense-limiter-toolkit/archive/refs/heads/main.tar.gz
    cd /tmp && tar xzf plt.tar.gz && cd pfsense-limiter-toolkit-main
    sh install.sh

Deinstallieren: `pkg delete pfSense-pkg-ShaperClassGen`. Sollen Queues und
Regeln mit weg, vorher im Klassen-Generator *Remove generated objects* klicken.

## Erste Schritte

1. Limiter anlegen (Firewall > Traffic Shaper > Limiters), je WAN einen für
   Download und einen für Upload, Scheduler **WF2Q+**, Queue-Management
   **Tail Drop**, etwas unter der echten Leitungsrate (Kabel etwa 80–85 %,
   VDSL etwa 90 %). Shaping wirkt nur, solange der eigene Limiter der Engpass ist.
2. Firewall > Shaper Class Generator: Limiter den Gateways zuordnen,
   Interfaces aktivieren, je Interface ein kurzes Tag und eine Priorität setzen.
3. Klassenschema und Erkennung wählen, dann **Preview** und
   **Generate / Update**.
4. Einmal die States zurücksetzen (Diagnostics > States > Reset States). Spätere
   Änderungen, die Queues entfernen oder ihnen neue Nummern geben (pfSense nummeriert
   in der Reihenfolge der Konfiguration, ein neues Interface verschiebt also die
   folgenden), zeigen einen Knopf **Reset states**: bestehende Verbindungen behalten
   ihre alte Queue-Nummer.

Ersetzt oder entfernt werden nur eigene Objekte des Pakets (Beschreibung mit
`[SCG]` oder `SCG Pipe`).

## Klassen

![Klassen-Generator mit dem Vier-Klassen-Schema](docs/images/classes.png)

| Schema | Klassen (Gewicht) |
|---|---|
| **4 Klassen** (Standard) | qRealtime 100 (Telefonie, Spiele, DNS/NTP/ICMP, Echtzeit-Geräte), qInteractive 50 (SSH, RDP, TeamSpeak), qDefault 20, qBulk 2 (P2P, Mail, Bulk-Geräte) |
| **7 Klassen** | qControl 100, qVoIP 100, qGames 60, qOthersHigh 40, qDefault 20, qOthersLow 8, qP2P 3 |

Queue-Gewicht = Klassengewicht × Interface-Priorität (hoch 1,0, mittel 0,5,
niedrig 0,2 oder eigener Wert).

## Was erzeugt wird

![Limiter-Queues je Interface und Klasse mit Gewichten und Live-Raten](docs/images/queues.png)

- **Queues** `D<n>_<Tag>_<Klasse>` (Download) und `U<n>_<Tag>_<Klasse>` (Upload)
  unter jedem Limiter-Paar.
- **Floating-Match-Regeln** oben in der Floating-Liste. Die Interface-Regeln
  markieren den Verkehr mit Interface und Klasse; auf jedem Gateway-Interface
  steckt eine Regel ihn in die Queues dieses Gateways. So folgt die Queue der
  Leitung, die eine Verbindung wirklich nutzt (Failover, Lastverteilung,
  Policy-Routing). Ports einer Klasse stehen in Port-Aliasen `SCG_P_…`.
- **Lokaler Verkehr** (`SCG_LOCALNETS`: RFC 1918, ULA, Link-Local, Multicast)
  wird nie geshapt.
- **Verbindungen aus dem Internet** (Port-Weiterleitungen, Option, Standard an)
  landen in qDefault des Ziel-Interfaces. Port-Weiterleitungen mit *Filter rule
  association: Pass* überspringen alle Filterregeln und bleiben ungeshapt; der
  Klassen-Generator listet sie auf. Dasselbe gilt für Ports, die Programme über
  UPnP IGD & PCP öffnen: Der Klassen-Generator warnt, wenn der Dienst an ist,
  und Limiter Live kennzeichnet diese Verbindungen als *UPnP/PCP mapping*. Damit
  ein Host geshapt bleibt, ihn in den UPnP-ACL-Einträgen sperren.
- **Verwaiste Objekte:** Wird ein geshaptes Interface oder Gateway in pfSense
  gelöscht, bietet der Klassen-Generator *Remove orphaned objects* an.

*Shaping mode > Ein Limiter-Paar für alle Interfaces* ist die einfachere
Alternative für ein einzelnes WAN (Queues `D_<Tag>_<Klasse>` / `U_<Tag>_<Klasse>`).

**VPN-Tunnel:** Neue Gateways starten *nicht geshapt*. Unter jedem VPN-Gateway
empfiehlt die Seite eine Einstellung:

| Tunnel | Einstellung |
|---|---|
| OpenVPN-Client über eine Gateway-Gruppe | der Gruppe folgen |
| OpenVPN-Client an einem WAN | Limiter dieses WANs |
| OpenVPN-Client auf *any*, WireGuard | dem Standard-Gateway folgen |
| OpenVPN-Server | meist nicht geshapt |

## Spiele erkennen

![Spiele-Erkennung: Herstellerports, Gameserver und Anbieternetze](docs/images/games.png)

pf sieht nur Adressen, Ports und Protokolle; deshalb gibt es vier Wege, kombinierbar:

1. **Echtzeit-Geräte, nur UDP** (empfohlen): Konsolen, Gaming-PCs, Telefone;
   nur UDP außer 443 kommt in die Echtzeit-Klasse, Downloads bleiben normal.
2. **Anbieternetze per AS-Nummer** (Valve, Riot, Blizzard, Sony, eigene) als
   URL-Table-Aliase, UDP außer 443.
3. **Portlisten der Hersteller** (Steam, PlayStation, Xbox, Riot, Call of Duty,
   Minecraft).
4. **Eigene Gameserver** (IPs, Netze, Hostnamen, Alias): aller Verkehr.

**Vorlagen** ergänzen Spiele, Anwendungen und P2P als kleine JSON-Dateien
(*Templates* im Klassen-Generator: importieren, exportieren, entfernen).
Format und Beispiele: [`templates/`](templates/). Breite Portbereiche fangen
auch anderen Verkehr; wer einen UDP-Bereich auf einem Interface nutzt
(`<if>` z. B. `igb1`):

```
pfctl -ss | awk '$1=="<if>" && $2=="udp" && $4=="<-" {n=split($3,a,":"); p=a[n]+0; if (p>=12000 && p<=65000) print}'
```

## Autorate

![Autorate-Einstellungen und Dienststatus](docs/images/autorate.png)

Firewall > Traffic Shaper > Autorate passt die laufende Limiter-Bandbreite an;
die gespeicherte Konfiguration bleibt unverändert.

- Pingt Reflektoren mehrmals pro Sekunde. Latenz über der Schwelle (Standard
  +30 ms) heißt Stau: Die belastete Richtung wird gesenkt. Freie Leitung unter
  Last: +2 % je Takt bis zum Maximum.
- **ICMP-Timestamp** (empfohlen) misst Upload- und Download-Verzögerung
  getrennt, gesenkt wird nur die gestaute Richtung. Reflektoren werden
  automatisch aus
  [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors)
  für das eigene Land gewählt.
- Bei ruhiger Leitung kehrt das Limit zur gelernten Basis, zur Basis oder zur
  Limiter-Bandbreite zurück (wählbar).
- Antwortet 5 s lang kein Ping-Ziel (z. B. ICMP gesperrt), kann Autorate nicht
  messen: Die Limits gehen auf diesen Ruhewert und werden unter Last nicht
  angehoben, bis wieder Antworten kommen (Log-Eintrag, Hinweis in Limiter Live).
- Ein Prozess je Gateway mit eigenen Werten und Verlauf. Gateways mit
  *Limited data volume* werden selten und im Leerlauf gar nicht gepingt.
- Dienst: `/usr/local/etc/rc.d/scg_autorate.sh start|stop|restart|status`.
  Beim Stoppen gilt wieder die konfigurierte Bandbreite.

Angelehnt an [cake-autorate](https://github.com/lynxthecat/cake-autorate)
(lynxthecat); eigene Umsetzung, kein Code übernommen.

## Limiter Live

![Limiter Live: Latenzband und Autorate-Zustand](docs/images/live.png)

Status > Limiter Live zeigt Limiter, Queues (Rate, Anteil, Drops, fairer
Anteil), Interfaces (WAN → VPN → geshapt → nicht geshapt), eine Klassenmatrix,
Latenz und den Autorate-Zustand, mit Graphen über 5 Minuten und 1–48 Stunden.

- **Latenz je Interface** (Option im Klassen-Generator): Die pfSense pingt durch
  die Queue jedes Interfaces; so sieht man, ob höhere Gewichte unter Last
  wirklich weniger Latenz bekommen.
- **Reset states** je Interface und **Kill** für Verbindungen, die an den
  Limitern vorbeilaufen können (vor dem letzten *Generate / Update*
  gestartet). Diese Knöpfe brauchen das Recht für den Klassen-Generator.
- **„Nicht geshapt“ aufgeteilt:** Verbindungen geshapter Interfaces, die nicht
  durch ihre Queues liefen (beim Interface angezeigt, mit *Reset states*),
  Port-Weiterleitungen, VPN-Tunnel-Overhead, die pfSense selbst und der Rest.
  Gemessen aus den Zählern der pf-States im selben Zeitfenster wie die Queues.
- Lehnt pf die Firewall-Regeln ab (Syntaxfehler, aus dem Toolkit oder einer
  anderen Regel), meldet *Generate / Update* das, und Klassen-Generator und
  Limiter Live zeigen einen roten Hinweis, bis ein späteres Neuladen klappt:
  Die Firewall läuft dann noch mit den alten Regeln.
- Braucht `net.inet.ip.dummynet.expire=0`; die Seite setzt es per Klick.

## Speedtest

![Speedtest-Verlauf: Download, Upload und Latenz unter Last](docs/images/speed.png)

Status > Speedtest misst die rohe Leitung von der pfSense aus (curl gegen
speed.cloudflare.com), standardmäßig alle 30 Minuten: Download, Upload und Ping
im Leerlauf und unter Last. Autorate pausiert währenddessen. Ein manueller Test
kann *exklusiv* laufen (alle Limiter etwa 30 s gedrosselt). **Datenvolumen
beachten**: bei 1 Gbit/s etwa 1 GB je Test.

## Grenzen

- Limiter können TCP-ACKs nicht trennen (nur ALTQ kann das); die oberste
  Klasse enthält stattdessen DNS, NTP und ICMP.
- WF2Q+ teilt nach Gewicht, keine strikte Priorität.
- Auf eigenen Pass-Regeln geshapter Interfaces keine Pipes setzen.
- Eigene öffentliche IPv6-Präfixe zu den lokalen Netzen hinzufügen, sonst wird
  IPv6 zwischen VLANs geshapt.
- CoDel geht auf einer Queue verloren, wenn pfSense ihren Limiter bei
  laufendem Verkehr neu lädt (Grenze des Kernels, Konsolenmeldung
  `config_aqm … flowset busy`), z. B. bei Gateway-Ereignissen. Der
  Klassen-Generator legt die betroffenen Limiter nach *Generate / Update* neu
  an, der Autorate-Dienst repariert sie innerhalb etwa einer Minute
  (*Repair CoDel automatically*, standardmäßig an; braucht Autorate oder die
  Latenzmessung), und Limiter Live warnt und bietet *Re-create limiters* an.

## Lizenz

Apache License 2.0, siehe [LICENSE](LICENSE). Erkennungslisten abgeleitet aus
`traffic_shaper_wizard_multi_all.inc` (pfSense, Apache License 2.0).
