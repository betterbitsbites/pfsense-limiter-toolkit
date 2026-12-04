# Templates for games and applications

Import these files in the Class Generator under *Templates* (*Import
templates*). Several files can be imported at once; a file may also hold a
JSON list of templates. *Export all* writes the built-in entries as templates
to copy from.

## Format

```json
{
  "format": "shaperclassgen-template/1",
  "kind": "game",
  "id": "fortnite",
  "label": "Fortnite",
  "role": "games",
  "entries": [
    { "proto": "udp", "ports": "12000-65000" },
    { "proto": "tcp/udp", "ports": "3074", "side": "both" }
  ],
  "asns": [ "AS64500" ],
  "note": "where the ports come from"
}
```

| Field | Values |
|---|---|
| `format` | always `shaperclassgen-template/1` |
| `kind` | `game`, `app` or `p2p` |
| `id` | 1–32 characters `a-z 0-9 _ -`, not a built-in id |
| `label` | name shown in the lists, max. 60 characters |
| `role` | class by role: `control`, `voip`, `games`, `interactive`, `default`, `low`, `p2p` (fits both class schemes); default: `games`, `p2p` or `default` by kind |
| `entries` | 1–64 entries: `proto` `tcp`, `udp` or `tcp/udp`; `ports` `N` or `N-M`; `side` `dst` (server port, default), `src` (local port) or `both` |
| `asns` | games only, max. 16: publisher networks, matched like the built-in game networks (UDP except 443) |
| `note` | optional, max. 200 characters (source of the ports) |

Use only ports the vendor documents for game or voice traffic. Download ports
(TCP 80/443, QUIC) do not belong in a priority class.

## Files

| File | Content |
|---|---|
| `fortnite.json` | Fortnite, UDP ports from Epic Games support |
| `mumble.json` | Mumble voice chat, port 64738 |
