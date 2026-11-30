# score-addon-clx

An [ossia score](https://ossia.io) add-on that receives Clockworks CLX: deck data from Clockworks Server (Serato, Traktor, rekordbox) or Clockworks Viewer.

## Install

1. Copy this folder into score's packages folder: `~/Documents/ossia/score/packages/score-addon-clx`.
2. In score, open Settings > Packages and install the SDK. Restart score. score compiles the add-on when it starts.
3. In the Device Explorer, add a device and pick **Clockworks CLX** (Network).

## Settings

| Setting | Default | |
|---|---|---|
| Port | 3650 | CLX UDP port |
| Multicast | on | Also join the multicast group |
| Multicast group | 239.0.0.1 | |
| Decks | 4 | Decks shown, 1 to 8 |
| Request waveforms | off | Ask senders for waveforms and show them as `deck/N/waveform` |

The device announces itself to senders every 5 seconds, so titles, beat grids and cues come through without waiting for the next track load.

## Tree

- `deck/N/`: `title`, `artist`, `album`, `position` (s), `normalized_position`, `length` (s), `bpm`, `pitch`, `beats`, `bars`, `beat_in_bar` (1 to 4), `state`, `eq` (low, mid, high), `upfader`, `beatgrid` (beat times in s), `cues` (cue times in s), `waveform` (peak per pixel, 0 to 1)
- `mixer/`: `crossfader`, `active`, `app_state`
- `leader/`: `live_deck`, `position`, `project`
- `event/`: `name`, `deck`, `values`

## Notes

- A unicast packet reaches only one app on a machine. If another CLX receiver already holds port 3650 on the same computer, have the sender use multicast.
- `bars` is CLX `Position2`; `beats` is `bars` times 4.
