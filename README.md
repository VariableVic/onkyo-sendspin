# onkyo-sendspin

Turns an **Onkyo TX-8150** network receiver (2015) into a native [Sendspin](https://www.sendspin-audio.com/) player for
[Music Assistant](https://www.music-assistant.io/): lossless, in sync with your other Sendspin players, and running on the receiver itself.

> **Unofficial and experimental.** Not made, approved or supported by Onkyo, Sendspin or Music Assistant. It changes how
> your receiver starts. It works on one TX-8150; nobody has tried it on another one yet. Use it at your own risk.

## What you get

- 44.1 to 192 kHz, 16 or 24 bit, played at the rate of the source.
- Playing alone, the player leaves every sample as Music Assistant sent it. In a group it adds or drops a single sample now and then to
  stay in sync. See [Alone or in a group](#alone-or-in-a-group).
- Volume and mute in both directions, using the receiver's own volume. The receiver switches on and to NET when music starts.
- Title, artist and album on the front display, with long titles scrolling.
- A **Sendspin** entry in the NET menu: Enter starts the music. It takes the place of **Pandora**, which then no longer works.
- Everything else (AirPlay, Spotify, DLNA, radio) stays as it was.

**Spotify:** Onkyo [has announced](https://onkyo.com/press/spotify-connect-service-discontinuation-for-select-onkyo-products) that the built-in
Spotify Connect of the TX-8150 (and the TX-8130, TX-8140 and TX-8160) stops on December 31, 2026. Spotify through Music Assistant does not
use that part of the receiver.

Longest session measured in sync with another player: 99 minutes, no dropouts, clock 15 ppm off and corrected. In about 14 hours of logged
playing there was one short dropout, cause unknown.

**Status:** the player and shim are the ones running on that receiver. The installer in this repository (settings, `pair`, `uninstall`) is a
generalised version that has so far only been tested in a sandbox.

## Alone or in a group

The receiver's clock runs slightly slower or faster than Music Assistant's (15 ppm on the one measured, about 1 ms per minute).

- **Alone**, nobody hears that, so the player follows its own clock and changes no samples.
- **In a group** it corrects, so that all speakers stay together.

Sendspin does not tell a player who else is in its group, so it goes by the group's name: its own name means alone. **If you add a speaker to
the Onkyo's own group while it plays, it does not notice** and slowly drifts away from that speaker. Stopping and starting the music puts it
right again, for a while. If you often play in a group, install with `TIGHT=1`: it then always corrects.

Music Assistant can change the audio itself before it is sent, for example with volume normalisation or an equalizer.

Tested with 44.1 kHz; the part without corrections has not been tested at 96 or 192 kHz.

## Is my receiver supported?

You need:

- a TX-8150 (or, at your own risk, one of the [related models](#related-models)) whose main program, `/opt/onkyo/avr/bin/netapp`, is exactly 3868900 bytes. That is the one in firmware package
  `ONKRCV0002_..._107` (MD5 `586892176eaa1f8e9f13e78731735abc`). The installer refuses any other;
- a **root shell on the receiver** (telnet). On the receiver this was made on, that was possible. Whether it is on every TX-8150 is
  not known, and this project does not open one for you;
- Music Assistant with Sendspin (tested with 2.11.0).

### Related models

These share the TX-8150's firmware package, `ONKRCV0002`, and are all named in its audio program. They are **likely candidates, but
untested**:

| Model | Same package seen for |
|---|---|
| Onkyo TX-8130 | 1.07, the version this project needs |
| Onkyo TX-8140 | 1.03; its latest firmware number (1050-4000-0000) also matches the TX-8150's |
| Onkyo TX-8160 | 1.03; its latest firmware number (1050-4000-0000) also matches the TX-8150's |
| Integra DTM-40.7 | 1.05 |

They very likely have the same kind of processor (TI DA830 / OMAP-L137), but that has not been checked on the hardware. The display and
the NET menu may behave differently. The installer checks the size of `netapp`, not the model, so it **will not stop you** on these
receivers if they run the same firmware.

If you try one, please report the model, the firmware version and what happened. Never share `sendspin.json`: it holds the player's keys.

## How it stays safe

- No firmware is flashed. Onkyo's programs are not modified: the changes to `netapp` are made in memory, each time it starts.
- The installer checks its downloads, reads them back from flash, and only then adds one line to the boot sequence.
- After three starts in a row that go wrong, it switches itself off.
- A factory reset wipes it.

Never restart `netapp` while music plays: the sound stays corrupted until you unplug the receiver.

## Install

First [build](#build) the files, then serve them from your computer:

```sh
python3 -m http.server 8098 -d dist
```

On the receiver, with nothing playing:

```sh
mkdir -p /tmp/avr && cd /tmp/avr
wget http://<your computer>:8098/install.sh
WEB=http://<your computer>:8098 SERVER=<address of Music Assistant> sh install.sh
```

Optional: `NAME="Living room"`, and `MAC=<the MAC address AirPlay shows>` so that Music Assistant sees one device instead of two.
`TIGHT=1` keeps it in tight sync when it plays alone too, see [above](#alone-or-in-a-group).

Unplug the receiver for 10 seconds, plug it in, and pair it once:

```sh
/etc/init.d/sendspin pair
```

Start pairing in Music Assistant; the code appears in the shell.

### Update

Pause the music, run the installer again (`WEB=... sh install.sh` is enough, your settings stay), then:

```sh
/etc/init.d/sendspin reload
```

The menu does not react until `netapp` has started again.

### Commands

| `/etc/init.d/sendspin ...` | |
|---|---|
| `status` | is it running, and the last log lines |
| `pair` | pair with Music Assistant |
| `restart` | restart the player only |
| `reload` | restart `netapp` too, for a new version |
| `off` / `on` | from the next power cycle on |
| `uninstall` | remove everything; done after a power cycle |

`sendspin.json` in `/var/opt/onkyo/avr/spotify/sendspin` holds your keys. Do not share it.

## Build

On macOS or Linux, with `git`, `cmake`, `ninja`, [`zig`](https://ziglang.org/) 0.17 and an `arm-linux-gnueabi` g++:

```sh
player/build.sh                 # dist/sendspin-onkyo
shim/build.sh <onkyo-lib>       # dist/avrshim.so
install/make.sh                 # dist/install.sh
```

`<onkyo-lib>` is a copy of the `/lib` folder of **your own receiver**. The shim links against those libraries. They belong
to Onkyo and others, so they are not in this repository; please do not add them.

## More

- [How it works](docs/how-it-works.md), including what was learned about the receiver
- [Tests](docs/testing.md)

## License

[Apache 2.0](LICENSE). The player contains sendspin-cpp and other libraries, see [NOTICE](NOTICE). Onkyo, Pandora and other names belong
to their owners.
