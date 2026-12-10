# pfSense Limiter Toolkit (pfSense-pkg-ShaperClassGen 0.7.19)

[English](README.md) · Deutsch

![pfSense Limiter Toolkit: 12,8 ms Ping im Mittel bei 803 Mbit/s Download](docs/images/hero.png)

Klassen-Generator für den pfSense Traffic Shaper. Legt Klassen als
**Limiter-Child-Queues** unter deinen eigenen Limitern an und erzeugt die
Port-Matchings des Wizards als **Floating-Match-Regeln**.

## Klassenschemata

![Klassen-Generator mit dem 4-Klassen-Schema](docs/images/classes.png)

| Schema | Klassen (Gewicht) |
|---|---|
| **4 Klassen** (Standard für neue Installationen) | qRealtime 100 (Telefonie, Spiele, DNS/NTP/ICMP, Echtzeit-Geräte), qInteractive 50 (SSH, RDP, VNC, TeamSpeak), qDefault 20, qBulk 2 (P2P, Mail, Bulk-Geräte/Strafbox) |
| **7 Klassen** (wie der pfSense-Wizard) | qControl 100 (früher qACK), qVoIP 100, qGames 60, qOthersHigh 40, qDefault 20, qOthersLow 8, qP2P 3 |

Bestehende Konfigurationen bleiben beim Update auf dem 7-Klassen-Schema;
qACK wird dabei automatisch zu qControl. Beim Wechsel des Schemas im GUI
werden Klassen und App-Zuordnungen automatisch umgerechnet und zur Kontrolle
angezeigt; erst „Erzeugen / Aktualisieren“ ersetzt Queues und Regeln. Danach
einmal die States zurücksetzen (Diagnostics > States > Reset States).

## Installation (auf der pfSense, als root)

### Fertiges Paket (pfSense CE 2.8.1, 2.9.0, 2.9.1)

    pkg-static add https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg

`<version>` durch die eigene pfSense-Version ersetzen (`2.8.1`, `2.9.0` oder `2.9.1`).

Update: vorher die alte Version entfernen (Einstellungen bleiben erhalten):

    pkg-static delete -y pfSense-pkg-ShaperClassGen
    pkg-static add https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases/latest/download/pfSense-<version>-pkg-ShaperClassGen.pkg

Jedes [Release](https://github.com/betterbitsbites/pfsense-limiter-toolkit/releases)
enthält ein Paket pro unterstützter pfSense-Version
(`pfSense-<Version>-pkg-ShaperClassGen.pkg`); es lässt sich nur auf der
pfSense-Version installieren, für die es gebaut wurde. Für andere Versionen
das Paket mit `install.sh` auf der pfSense selbst bauen:

### Auf der pfSense bauen (jede Version)

    fetch -o /tmp/plt.tar.gz https://github.com/betterbitsbites/pfsense-limiter-toolkit/archive/refs/heads/main.tar.gz
    cd /tmp && tar xzf plt.tar.gz && cd pfsense-limiter-toolkit-main
    sh install.sh

Die Befehle funktionieren auch in der Standard-Shell tcsh. Update: dieselben
Befehle erneut ausführen; Einstellungen bleiben erhalten.

`install.sh` baut mit `pkg create` ein echtes Paket und installiert es mit
`pkg add`. Danach: **Firewall > Shaper Class Generator** (zusätzlich als Tab
im Traffic Shaper).

Deinstallation: `sh uninstall.sh` bzw. `pkg delete pfSense-pkg-ShaperClassGen`.
Erzeugte Queues/Regeln bleiben dabei erhalten, vorher ggf. in der GUI
„Generierte Objekte entfernen“ klicken.

## Sprache

Die Oberfläche folgt der Sprache der pfSense (System > General Setup >
Language): Deutsch bei `de_*`, sonst Englisch.

## Ablauf

1. Gerüst manuell anlegen: Firewall > Traffic Shaper > Limiters
   - `LimDown` 950 Mbit/s, Scheduler **WF2Q+**
   - `LimUp` 47 Mbit/s, Scheduler **WF2Q+**
   (optional eigene Limiter pro VLAN – die Zuordnung ist je Interface wählbar)
2. Klassen-Generator öffnen, VLANs aktivieren, Kürzel und Priorität setzen
3. Matchings auswählen, **Vorschau**, dann **Erzeugen / Aktualisieren**

Erneutes Erzeugen ersetzt nur die eigenen Objekte (erkennbar an `[SCG]` bzw.
`SCG:` in der Beschreibung). Queue-Nummern bleiben stabil. Jede Änderung
landet in der Config-History (Diagnostics > Backup & Restore > Config History).

## Live-Status

![Limiter Live: Latenzband und Autorate-Zustand](docs/images/live.png)

![Limiter-Queues je Interface und Klasse mit Gewichten und Live-Raten](docs/images/queues.png)

**Status > Limiter Live** zeigt alle Limiter und ihre Child-Queues live:
Rate, Anteil an der Limiter-Bandbreite (Balken), Pakete/s, Drops und aktive
Flows. Gibt es Queues nach dem Schema `D_/U_<Kürzel>_<Klasse>`, erscheint
oben zusätzlich eine Matrix Interface × Klasse mit Download und Upload. Die
Priorität darin wird live aktualisiert; „nicht übernommen“ zeigt an, dass
gespeicherte Prioritäten oder Gewichte noch nicht erzeugt wurden.
Der Autorate-Dienst hält Latenz, Limit und Durchsatz der letzten 5 Minuten
vor; die Verläufe sind beim Öffnen der Seite sofort vollständig. Ein
kombinierter Graph (markiert als *Test*) zeigt Latenz und beide Richtungen in
einem Diagramm: Latenz in ms links, Durchsatz und Limit in % des
Autorate-Maximums rechts, echte Werte beim Überfahren mit der Maus. Ein zweiter kombinierter Graph zeigt
den Verlauf über 1–48 Stunden (wählbar, nur für diesen Graphen) aus
Minutenwerten, die der Dienst in `/var/db/scg_autorate_history.jsonl`
speichert (48 h; bei RAM-Disk für /var nach Neustart weg). Speedtest-Zeiten
sind hinterlegt.
Die Seite funktioniert mit beliebigen Limitern, auch ohne den Generator.
Jeder Queue-Balken hat einen Strich beim fairen Anteil der Queue, also
dem, was sie bekommen kann, wenn sie mehr will (markiert als *Test*;
berechnet wie WF2Q+ den Limiter aufteilt: Queues, die weniger als ihren
Anteil nutzen und nichts verwerfen, geben den Rest nach Gewicht ab): rot = verwirft gerade Pakete, orange = am oder über
dem Anteil, grün = darunter. Jedes Panel hat im Kopf ein Kästchen *Anzeigen*; ausgeblendete Panels
zeigen nur noch den Kopf (wird pro Browser gespeichert).

Für stabile Werte muss `net.inet.ip.dummynet.expire=0` gesetzt sein, sonst
löscht dummynet kurz leere Queues samt Zählern. Die Seite bietet dafür einen
Knopf an (setzt den Wert sofort und als System Tunable).

### Verbindungen und States

- Interfaces mit Policy-Routing (z. B. ein VLAN, das nur über VPN-Tunnel
  hinausgeht) zeigen **über …** mit dem Anteil je Gateway; VPN-Tunnel zeigen,
  welche Interfaces sie **tragen**.
- **States zurücksetzen** neben jedem Interface im Panel *Interfaces* beendet
  alle Verbindungen dieses Interfaces; Programme verbinden sich über die
  aktuellen Queues neu (sinnvoll nach „Generate / Update“). Bei einem
  VPN-Tunnel beendet er die Verbindungen durch den Tunnel (samt ihrer States
  auf der Innenseite); der Tunnel selbst bleibt bestehen.
- **Verbindungen, die an den Limitern vorbei laufen können** listet nach Rate
  die Verbindungen geshapter Interfaces, die vor dem letzten „Generate /
  Update“ begannen, aus dem Internet gestartete Verbindungen
  (Port-Weiterleitungen), die nicht geshapt sind (Option aus, Ziel-Interface
  nicht geshapt oder vor den Inbound-Regeln gestartet), und Verbindungen der pfSense
  selbst, jeweils mit **Kill**-Knopf. pf zeigt nicht, welche Queue eine
  Verbindung nutzt; es sind also Kandidaten. Die Knöpfe (auch „States
  zurücksetzen“, die Expire-Korrektur und das Neuanlegen der Limiter)
  brauchen zusätzlich das Recht für Firewall > Shaper Class Generator; das
  Recht für Limiter Live allein zeigt nur an.

### Latenz je Interface

Zeigt, ob Interfaces mit höherem Gewicht unter Last wirklich eine niedrigere
Latenz bekommen. Die normale Latenzmessung läuft von der pfSense selbst und
passiert nie einen Limiter, sie zeigt also nur die Leitung. Mit
*Klassen-Generator > Optionen > Latenz je Interface messen* (und Erzeugen):

- Jedes geshapte Interface bekommt einen eigenen DSCP-Wert (DSCP-Pool 2,
  `xxxx11`, für lokale Nutzung reserviert; höchstens 16 Interfaces) und eine
  Floating-Match-Regel: Interfaces mit Gateway, Richtung *out*, ICMP Echo
  Request von *This firewall (self)* mit diesem DSCP-Wert →
  `U_<Kürzel>_<Klasse>` / `D_<Kürzel>_<Klasse>`.
- Die Queue ist neben der Option wählbar. Standard ist die interaktive
  Klasse (qInteractive, bei 7 Klassen qOthersHigh): Der Vergleich soll zeigen,
  wie gut der Shaper bevorzugten Verkehr schützt. Die Echtzeit-Klasse zeigt
  den besten Fall, qDefault den gewöhnlichen Verkehr. Beim Wechsel des
  Schemas wird die Wahl mit den übrigen Klassen umgeschlüsselt.
- Der Autorate-Dienst (auch im reinen Messbetrieb) pingt die Autorate-Ziele
  je Interface etwa 5-mal pro Sekunde mit diesem DSCP-Wert und eigener
  ICMP-ID; pf legt dafür einen eigenen State an, der durch die gewählte Queue
  des Interfaces läuft. Die ID wechselt alle 5 Minuten und nach
  Konfigurationsänderungen, damit ein State, der vor der Regel entstand,
  nicht bleibt. Last: wenige kbit/s je Interface. Während Speedtests
  pausiert.
- Limiter Live zeigt je Interface eine Zeile, nach Gewicht sortiert, dazu
  eine WAN-Referenzzeile (gleiche Ziele, ohne Queue): Mittel und P95 der
  letzten 10 s, *Wartezeit Queue* = Interface-Latenz minus WAN-Referenz (rot
  ab 25 ms) und ein Verlauf der letzten 2 Minuten.
- Mit *Queues per gateway* hat jedes Gateway eigene Probe-Regeln (eigene
  Queues `U<n>_/D<n>_<Kürzel>_<Klasse>`), und der Autorate-Prozess jedes
  Gateways pingt von dessen Adresse, durch dessen Queues, gegen dessen
  Referenz. Limiter Live zeigt je Gateway einen Abschnitt: das Gateway mit
  der Standardroute alle Interfaces, die anderen nur Interfaces mit Verkehr
  durch ihre Queues in den letzten 5 Minuten (nur diese werden dort
  gepingt). Gateways mit *Begrenztes Datenvolumen* werden nicht gemessen.

## Autorate

![Autorate-Einstellungen und Dienststatus](docs/images/autorate.png)

Autorate ist angelehnt an [cake-autorate](https://github.com/lynxthecat/cake-autorate)
(OpenWrt) von lynxthecat und Mitwirkenden; es ist eine eigenständige
Umsetzung für dummynet-Limiter, Code wurde nicht übernommen. Die Liste der
ICMP-Timestamp-Reflektoren stammt von [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors).

**Firewall > Traffic Shaper > Autorate** regelt die Bandbreite der Limiter
laufend nach. Download-Shaping wirkt nur, solange der eigene Limiter die
engste Stelle ist; schwankt die Leitung (z. B. abends überlastetes
Kabelsegment), wird der Limiter automatisch nachgeführt.

- Der Dienst pingt 2–3 Ziele (Standard 1.1.1.1, 9.9.9.9, 8.8.8.8) mehrmals
  pro Sekunde und lernt je Ziel die Grundlatenz.
- Mehrere Proben über der Schwelle (Standard +30 ms) = Stau. Ist die Richtung
  ausgelastet, wird der Limiter auf erreichten Durchsatz × 0,9 gesenkt.
- Schafft die Leitung weit weniger als das Limit (z. B. gestörter Upstream),
  erreicht keine Richtung 50 % Last. Hält der Stau dann 2 s an, wird die am
  stärksten genutzte Richtung trotzdem gesenkt, sobald sie mindestens 2 % des
  Limits und 0,5 Mbit/s erreicht.
- „Aus Limiter“ belegt Minimum/Basis/Maximum mit 5 % (mind. 1 Mbit/s) /
  100 % / 100 % vor, Upload-Basis 50 %.
- Freie Leitung unter Last: +2 % je Takt bis zum Maximum. Leerlauf: langsam
  Richtung Basiswert.
- Gelernte Basis (Standard): Autorate merkt sich die Rate, die zuletzt unter
  Last eine Weile ohne Stau lief, und startet die nächste Übertragung dort.
  Nach einem Stau fällt sie sofort mit; nach 5 Minuten ruhiger Leitung (wenig
  Last, kein Stau) kehrt sie langsam zum Basiswert zurück (etwa 30 Minuten),
  damit ein Stau von vor Stunden die nächste Übertragung nicht bremst. Ein paar
  Sekunden langsameres Anlaufen für einen Einzelnen ist der kleinere Preis als
  Sekunden mit hohem Ping für alle. Alternativ (*Bei ruhiger Leitung zurück
  zu*): **Basis, schnell** – in wenigen Sekunden zur Basis, wie cake-autorate
  unter OpenWrt – oder **Limiter-Bandbreite, schnell** – zur im Limiter
  eingestellten Bandbreite (innerhalb von Minimum und Maximum).
- Geändert wird nur der laufende Wert (`dnctl pipe N config bw …`); die
  Konfiguration bleibt unberührt. Nach einem Filter-Reload setzt der Dienst
  seinen Wert innerhalb eines Takts neu. Beim Stoppen/Deinstallieren wird die
  konfigurierte Bandbreite wiederhergestellt.
- Dienst: `/usr/local/etc/rc.d/scg_autorate.sh start|stop|restart|status`,
  Status in `/var/run/scg_autorate.json`, Anzeige in Limiter Live.

**Ersatzleitung (Failover).** Mit einer Gateway-Gruppe als Standard-Gateway
(z. B. Kabel als Tier 1, LTE/5G als Tier 2) merkt der Dienst innerhalb von
etwa 10 s, wenn die Standardroute auf das Ersatz-WAN wechselt. Mit
Ersatzwerten (Min/Basis/Max je Richtung) regelt er dieselben Limiter in den
Grenzen der Ersatzleitung weiter, mit eigener gelernter Basis – die
Klassengewichte wirken so auch auf der langsameren Leitung; ohne Werte
pausiert die Regelung. Während des Failovers pingt er nur die Echo-Ziele,
einmal pro Sekunde (Datenvolumen); Reflektoren und Latenz-Proben pausieren.
Mitglieder von Gateway-Gruppen zählen in Limiter Live als WAN.

**Queues je Gateway (mehrere Leitungen gleichzeitig).** Im Klassen-Generator
ordnet *Shaping-Modus > Queues per gateway* jedem Gateway (System > Routing)
ein Download-/Upload-Limiter-Paar zu statt den Interfaces. Die
Interface-Regeln markieren den Verkehr nur mit Interface und Klasse (pf-Tag);
auf jedem Gateway-Interface legen Floating-Regeln ihn in die Klassen-Queues
dieses Gateways (`D<n>_/U<n>_<Kürzel>_<Klasse>`). Die Queue folgt der Leitung,
über die eine Verbindung wirklich hinausgeht – bei Failover, Lastverteilung
oder Policy Routing. pfSense entscheidet, welches Gateway genutzt wird; das
Toolkit folgt nur dem Verkehr. Autorate läuft dann mit einem Prozess je
Limiter-Paar, jeweils mit eigenem Minimum/Basiswert (Maximum = Bandbreite des
Limiters), gelernter Basis, Verlauf und Reflektor-Auswahl, und pingt von der
eigenen WAN-Adresse. Jedes Gateway mit Verkehr wird geregelt, auch mehrere
gleichzeitig. Ein VPN-Gateway kann einer Gateway-Gruppe folgen (OpenVPN-Client
über eine Failover-Gruppe) oder dem Standard-Gateway der pfSense (z. B.
WireGuard, dessen Pakete der Standardroute folgen). Gateways mit *Begrenztes Datenvolumen* werden nur
mit den Echo-Zielen gepingt, einmal pro Sekunde, im Leerlauf gar nicht. Der
Moduswechsel braucht einmal einen State-Reset. Neue Installationen starten in
diesem Modus; vorhandene Einstellungen behalten ihren.

**VPN-Tunnel: welche Einstellung?** Der Klassen-Generator erkennt, wie der
Tunnel eines VPN-Gateways transportiert wird, und zeigt die empfohlene
Einstellung unter dem Gateway. Neue Gateways starten **nicht geshapt**, damit
nichts versehentlich geshapt wird (bei einer Neuinstallation bekommt nur das
WAN der Standardroute Limiter); für die genutzten Tunnel die Empfehlung
wählen. Gelb wird der Hinweis nur, wenn ein geshaptes Gateway von der
Empfehlung abweicht:

| Tunnel | Einstellung in ShaperClassGen |
|---|---|
| OpenVPN-Client, *Interface* = Gateway-Gruppe | dieser Gruppe folgen |
| OpenVPN-Client, *Interface* = ein WAN | die Limiter dieses WANs |
| OpenVPN-Client, *Interface* = any | dem Standard-Gateway der pfSense folgen |
| WireGuard | dem Standard-Gateway der pfSense folgen |
| OpenVPN-**Server** (z. B. Fernzugang) | meist nicht geshapt; zum Shapen die Limiter des WANs wählen |

Bei OpenVPN mit Failover-Gruppe als *Interface* des Clients besser die Gruppe
wählen (VPN > OpenVPN > Clients) statt *any*: dann startet pfSense den Client
nach einem Failover sofort neu. Bei *any* folgen die Pakete zwar auch der
Standardroute, pfSense startet den Client aber nicht neu – der Tunnel verbindet
sich erst nach seinem Keepalive-Timeout neu (außer der Server akzeptiert die
neue Adresse). WireGuard hat keine Interface-Einstellung und kommt mit einer
geänderten Adresse selbst zurecht.

**Ping-Art ICMP-Timestamp (je Richtung).** Ein Echo-Ping misst nur Hin- und
Rückweg zusammen; bei Stau weiß Autorate nicht, welche Richtung voll ist, und
senkt jede Richtung, die mindestens halb ausgelastet ist. Mit *ICMP-Timestamp*
schickt der Dienst Timestamp-Anfragen (ICMP-Typ 13). Die Antwort enthält die
Uhrzeit des Reflektors beim Eintreffen und beim Absenden; damit lässt sich die
Verzögerung in Upload und Download aufteilen. Die Uhren laufen nicht synchron;
der feste Versatz fällt heraus, weil nur der Anstieg über die Leerlaufwerte
jedes Reflektors zählt. Gesenkt wird nur die gestaute Richtung – ein voller
Upload drückt also nicht mehr den Download.

- Die Reflektoren stammen aus [tievolu/timestamp-reflectors](https://github.com/tievolu/timestamp-reflectors)
  (nicht im Paket enthalten). Die pfSense lädt die Liste einmal pro Woche
  (rund 15 MB; behalten werden nur die Einträge eines Landes, in
  `/var/db/scg_ts_candidates.json`).
- Automatische Auswahl: Land des WAN-Anschlusses aus dem Cloudflare-Trace
  (oder von Hand), 100 zufällige Einträge dreimal getestet; die besten 12
  werden danach 20 s mit der echten Rate (5/s) angepingt, nur die mit unter
  5 % Verlust bleiben. Die 4 mit der niedrigsten, gleichmäßigen Ping-Zeit
  werden genutzt, möglichst aus verschiedenen Netzen. Reflektoren, die nicht mehr antworten, werden durch
  Ersatz-Reflektoren abgelöst; die Auswahl wird täglich erneuert. Ergebnis in
  `/var/db/scg_ts_reflectors.json`; von Hand mit
  `php -f /usr/local/pkg/shaperclassgen_autorate.php select`.
- Statt der automatischen Auswahl lassen sich feste Reflektoren eintragen.
- Die Echo-Ziele bleiben in Gebrauch: als Ausweichziel, wenn kein Reflektor
  antwortet, und als Referenz für die Latenz je Interface (deren Proben
  bleiben Echo-Pings).
- Braucht die PHP-Erweiterung sockets (Raw-Socket, auf pfSense vorhanden);
  ohne sie nutzt der Dienst Echo.
- Diagnose: `php -f /usr/local/pkg/shaperclassgen_autorate.php probe <ip> ts`
  pingt einen Host mit dem Pinger des Dienstes in einem eigenen Prozess
  (auch `echo`, Anzahl und Abstand in ms als weitere Angaben).

Messmodus (Standard an): Der Dienst misst die Latenz auch, wenn Autorate aus
ist, und verstellt dann keine Limiter. Limiter Live zeigt den Verlauf der
letzten 120 s (Min–Max je Sekunde, Mittel, Grundlatenz, Schwelle, Verlust)
und Kennzahlen der letzten 10 s (Mittel, P95, Jitter, Verlust).

## Speedtest

![Speedtest-Verlauf: Download, Upload und Latenz unter Last](docs/images/speed.png)

**Status > Speedtest** (auch als Tab) misst regelmäßig (Standard alle
30 Minuten, zur Minute 7/37) die rohe Leitung direkt von der pfSense aus:

- Download und Upload mit curl gegen speed.cloudflare.com (mit Browser-Kennung
  und Referer, sonst antwortet Cloudflare bei großen Downloads mit 403), 4 parallele
  Verbindungen, je 10 s. Der Durchsatz kommt aus dem WAN-Zähler nach dem
  TCP-Anlauf; die reine curl-Rate wird zusätzlich gespeichert.
- Ping im Leerlauf, beim Download und beim Upload (Mittel, P95, Verlust) –
  zeigt Bufferbloat der Leitung.
- Läuft nur, wenn die Standardroute über das gewählte WAN geht; über eine
  Backup-Leitung (LTE/5G) wird der Test übersprungen und markiert.
- Ein manueller Test kann **exklusiv** laufen: Alle Limiter werden für etwa
  30 s auf wenige kbit/s gedrosselt, der Test hat die Leitung für sich.
  Laufende Downloads und Gespräche stocken oder brechen ab; Verkehr, der
  nicht durch Limiter läuft, ist nicht betroffen. Geplante Tests laufen nie
  exklusiv.
- Autorate pausiert während des Tests (Limiter bleiben, nichts wird gelernt,
  Latenz wird weiter aufgezeichnet). Die Pause endet spätestens nach
  2 × Dauer + 30 s von selbst.
- Graphen für 24 h bis 1 Jahr, Tabelle der letzten Ergebnisse, Schätzung des
  Datenvolumens (bei 800 Mbit/s und 30 Minuten etwa 1 GB je Test, ~1,4 TB im
  Monat!).
- Zeitplan per cron, Verlauf in `/var/db/scg_speedtest.jsonl` (bei RAM-Disk
  für /var nach Neustart weg). Manuell: `php -f
  /usr/local/pkg/shaperclassgen_speedtest.php manual`.

## Spiele erkennen

![Spiele-Erkennung: Hersteller-Ports, Spielserver und Anbieter-Netze](docs/images/games.png)

pf und dummynet können nur Adressen, Ports und Protokolle unterscheiden; eine
Anwendungserkennung wie früher Layer7 oder heute nDPI gibt es für Limiter
nicht. Das Paket bietet deshalb vier Wege, die sich kombinieren lassen:

1. **Echtzeit-Geräte, nur UDP** (empfohlen): Konsolen, Gaming-PCs und
   VoIP-Telefone als IP/Alias eintragen. Mit „Nur UDP-Verkehr“ landen nur
   UDP-Pakete außer Port 443 in der Echtzeit-Klasse; Downloads, Updates und
   Stores (TCP bzw. QUIC) bleiben in qDefault.
2. **Spielenetze nach Anbieter (ASN)**: Valve AS32590, Riot AS6507,
   Blizzard AS57976, Sony Interactive AS33353 und eigene
   AS-Nummern. Das Paket legt je ASN einen URL-Table-Alias `SCG_AS<Nummer>`
   an (täglich aktualisiert, Quelle einstellbar, Standard
   `https://asn.ipinfo.app/api/text/list/AS%s`) und erfasst nur UDP außer 443,
   weil z. B. Valve auch Steam-Downloads aus demselben Netz liefert.
   Spiele, die nur in AWS/Google Cloud laufen, werden so nicht erkannt.
3. **Aktuelle Port-Listen** nach Herstellerangaben: Steam, PlayStation Network,
   Xbox network, Riot Games, Call of Duty, Minecraft (Java TCP 25565–25600,
   Bedrock UDP 19132–19133) – nur Spielverkehr, keine
   Download-Ports. Die alte Wizard-Liste (Spiele von 2004–2010) steht
   eingeklappt darunter.
4. **Eigene Spielserver**: IPs, Netze, Hostnamen oder ein Alias. Der gesamte
   Verkehr dorthin (TCP und UDP) landet in der Spiele- bzw. Echtzeit-Klasse –
   für Spiele mit TCP oder wechselnden Ports, z. B. Minecraft Java. Das Paket
   legt dafür den Alias `SCG_GAMESERVERS` an; Hostnamen löst pfSense
   regelmäßig neu auf.

### Vorlagen (Spiele und Anwendungen selbst ergänzen)

Spiele, Anwendungen und Peer-to-Peer-Einträge, die nicht eingebaut sind,
lassen sich als **Vorlagen** ergänzen: kleine JSON-Dateien mit Name, Art,
Rolle (Klasse) und Ports. Im Klassen-Generator importiert *Templates* eine
oder mehrere Dateien (z. B. `Fortnite.json`), listet die importierten mit
*Export* und *Remove*, und *Export all* schreibt die eingebauten Einträge als
Vorlagen zum Abschreiben. Importierte Spiele und Peer-to-Peer-Einträge sind
gleich ausgewählt, Anwendungen bekommen die Klasse ihrer Rolle. Vorlagen
liegen in den Paket-Einstellungen (bleiben bei Neuinstallation, sind im
pfSense-Backup); ihre Ports landen in denselben Port-Aliasen wie die
eingebauten Einträge. Format und Beispiele: [`templates/`](templates/).

**Breite Portbereiche fangen anderen Verkehr mit.** Manche Hersteller nennen
große Bereiche (z. B. Fortnite: UDP 12000–65000); alles andere in diesem
Bereich bekommt dann dieselbe Klasse. Zeigt eine Echtzeit-Queue (z. B.
`U1_LAN_qRealtime`) in Limiter Live längere Zeit mehrere Mbit/s, auf der
pfSense nachsehen, welche Hosts den Bereich nutzen (`<if>` = echter
Interface-Name, z. B. `igb1`; Bereich anpassen):

```
pfctl -ss | awk '$1=="<if>" && $2=="udp" && $4=="<-" {n=split($3,a,":"); p=a[n]+0; if (p>=12000 && p<=65000) print}'
```

Jede Zeile zeigt das Ziel (Adresse:Port) und den lokalen Host. Anrufe,
Spiele und Fernwartung sind in Ordnung; große Übertragungen dort heißen:
Bereich in der Vorlage enger fassen oder das Spiel nur dort auswählen, wo
gespielt wird.

## Was erzeugt wird

- Pro aktivem Interface und Limiter 4 bzw. 7 Queues `D_<Kürzel>_<Klasse>` bzw.
  `U_<Kürzel>_<Klasse>`. Gewicht = Klassengewicht × Prioritätsfaktor
  (Hoch 1.0, Mittel 0.5, Niedrig 0.2, oder eigener Wert), begrenzt auf 1–100.
- Pro Interface Floating-Match-Regeln am **Anfang** der Floating-Liste (vor
  allen Quick-Regeln), Richtung *in*, Ziel `!SCG_LOCALNETS`. Vorhandene
  Trenner der Floating-Liste werden automatisch mitverschoben:
  1. Catch-all → qDefault
  2. Klassenregeln von niedrig nach hoch (4 Klassen: Bulk, Interactive,
     Realtime; 7 Klassen: P2P, OthersLow, OthersHigh, Games, VoIP, Control)
     – bei Match-Regeln gewinnt die letzte passende
  3. Strafbox bzw. Bulk-Geräte (falls gesetzt) ganz zuletzt
  In-Pipe = Upload-Queue, Out-Pipe = Download-Queue. Die Beschreibung zeigt
  die Pipes, z. B. `SCG Pipe U/D_ILAN_qGames Steam` = In `U_ILAN_qGames`,
  Out `D_ILAN_qGames`. Die Ports einer Klasse stehen in Port-Aliasen
  (`SCG_P_<Klasse>_TCP`, `_UDP`, `_TU` für beide, `_SRC` für Quellports;
  `SCG_P_NOQUIC` = UDP außer 443), so braucht jedes Interface nur eine Regel je
  Klasse und Protokoll. Erzeugte Aliase tragen in der Beschreibung *do not
  delete, used by ShaperClassGen rules*; sie werden bei jedem *Generate /
  Update* neu geschrieben.
- Alias `SCG_LOCALNETS` (RFC1918, ULA, Link-Local, Multicast): dieser Verkehr
  wird nie geshapt, Inter-VLAN bleibt also frei.
- *Optionen > Verbindungen aus dem Internet shapen (Port-Weiterleitungen)*
  (Standard an): je Interface eine Floating-Match-Regel auf den Interfaces mit
  Gateway, Richtung *in*, Ziel = Netz des Interfaces, In-Pipe =
  `D_<Kürzel>_qDefault`, Out-Pipe = `U_<Kürzel>_qDefault`. Eine
  Port-Weiterleitung läuft an den Interface-Regeln vorbei (sie kommt am WAN
  an); die Weiterleitung wirkt vor dem Filter, die Regel sieht also schon den
  Host innen. Verbindungen von innen treffen am WAN nur ihren bestehenden
  State, nie diese Regel. Im Modus *Queues per gateway* je Limiter-Paar und
  Interface eine Regel mit den Queues dieses Paares (`D<n>_/U<n>_`). Gateways
  mit demselben Paar (z. B. ein WAN und die VPN-Tunnel darüber) teilen sich
  eine Regel auf all ihren Interfaces; das gilt für Gateway-, Inbound- und
  Probe-Regeln.
- Optional (*Optionen > Latenz je Interface messen*): je Interface eine
  weitere Floating-Match-Regel am Ende des erzeugten Blocks, siehe
  [Latenz je Interface](#latenz-je-interface).
- **Verwaiste Objekte:** Wird ein geshaptes Interface oder Gateway in der
  pfSense gelöscht, bleiben seine generierten Regeln und Queues zurück. Der
  Klassen-Generator zeigt dann ein Feld *Orphaned objects* mit den
  betroffenen Interfaces und Gateways; *Remove orphaned objects* streicht sie
  aus den Einstellungen und aktualisiert die generierten Objekte
  (Queue-Nummern und Tracker-IDs unveränderter Regeln bleiben). *Generate /
  Update* entfernt sie ebenso. Für Interfaces oder Gateways, die es nicht mehr
  gibt, werden nie Regeln erzeugt, auch nicht, wenn der Autorate-Dienst die
  Gateway-Regeln nach einem Failover nachzieht.

## Grenzen

- **qControl** (früher qACK): Limiter können reine TCP-ACKs nicht separat
  einsortieren (das kann nur ALTQ). Die Klasse enthält deshalb DNS, DoT, NTP
  und ICMP.
- WF2Q+ verteilt gewichtet, ist aber nicht strikt priorisiert wie PRIQ.
- Verbindungen aus dem Internet (Port-Weiterleitungen) landen immer in der
  Klasse qDefault des Ziel-Interfaces; die Klassenregeln sehen nur
  Verbindungen, die innen beginnen.
- Auf den eigenen Pass-Regeln der VLANs keine In/Out-Pipes setzen, sonst
  überschreiben sie die Klassen.
- Eigene öffentliche IPv6-Präfixe in den lokalen Netzen ergänzen, sonst wird
  Inter-VLAN-IPv6 mitgeshapt.
- **CoDel und Änderungen im laufenden Betrieb:** Der Kernel setzt kein AQM
  mehr auf eine Queue, sobald ihr Limiter Verkehr getragen hat, und meldet
  `config_aqm Unable to configure flowset, flowset busy!`. Eine im laufenden
  Betrieb geänderte Queue verliert dadurch CoDel und arbeitet als Tail Drop
  mit voller Queue-Länge (unter Last deutlich höhere Latenz). Der
  Klassengenerator legt die betroffenen Limiter nach *Generate / Update* neu
  an; Limiter Live zeigt eine Warnung mit der Schaltfläche *Limiter neu
  anlegen*, wenn Queues ohne AQM laufen (auch nach Änderungen unter *Firewall >
  Traffic Shaper > Limiters*). `dnctl queue show` zeigt den Zustand am Ende
  jeder Queue-Zeile: `AQM CoDel …` = aktiv, `droptail` = kein AQM, nichts =
  konfiguriert, aber nicht aktiv. Beim Neuladen unveränderter Queues (Regel-
  oder Alias-Änderungen, *Filter Reload*) erscheint die Meldung auch, CoDel
  bleibt dabei aber erhalten.
- Das Paket kommt nicht aus dem Netgate-Repository. Nach einem pfSense-Update
  ggf. `sh install.sh` erneut ausführen.

Matching-Listen: abgeleitet aus `traffic_shaper_wizard_multi_all.inc`
(pfSense, Apache License 2.0).
