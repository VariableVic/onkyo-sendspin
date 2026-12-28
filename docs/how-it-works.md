# How it works

```
Music Assistant --Sendspin--> sendspin-onkyo --/tmp/avrpcm.sock--> avrshim.so inside netapp --> DSP --> speakers
                                    |        --/tmp/avrmeta.sock-->      "        --> front display
                                    +---------eISCP on 127.0.0.1:60128--> volume, power, input, menu
```

- **`player/`, `sendspin-onkyo`**: a static program around [sendspin-cpp](https://github.com/Sendspin/sendspin-cpp), with one small patch
  (`free-running.patch`, see [Playing alone](#playing-alone)).
- **`shim/`, `avrshim.so`**: a library loaded into Onkyo's main program `netapp` with `LD_PRELOAD`.
- **`install/`**: a start script that puts a wrapper over `netapp` with a bind mount before `init` starts it.

## The receiver

ARM926EJ-S without FPU, Linux 2.6.33, uClibc 0.9.29, 58 MB RAM. `/opt` is read-only squashfs and `/` is almost full, so the files live on the
partition for Spotify, which a factory reset wipes.

## Audio

`/dev/dsp` accepts audio, but it is not what the main speakers play. Those are fed over DSPLink by `ringio_sink` in Onkyo's `libavrsnd.so`,
which only works inside `netapp`. So the shim offers a socket and plays what arrives through Onkyo's own sinks, in the order its AirPlay player
uses. If an Onkyo source is playing, it answers "busy"; if one takes over, it lets go.

For synchronisation the player must know when each block is heard. The DSP takes blocks in bursts and holds about 123 KB: 350 ms at 44.1 kHz,
160 ms at 96 kHz. `DspClock` counts frames, measures how much the DSP holds, and follows its clock slowly.

### Playing alone

sendspin-cpp keeps the player on the server's timeline by adding or dropping frames. With the patch and `free_running` on, it moves the timeline
instead: each block's small error is added to `timeline_shift_us`, and the samples go out as they came. The shift goes back to 0 at a hard sync, a
seek, a new stream, a change of the output delay, or when `free_running` goes off; what had built up is then corrected as usual.

`main.cpp` turns it on while the group has the player's own name (`on_group_state`), unless it was started with `-s`. The protocol gives a player
the name of its group but not the members.

The CPU has no atomic instructions that newer compilers expect; `toolchain/kuser_atomics.c` supplies them through the kernel's helper.

## Display and menu

The addresses in `shim/` are for one version of `netapp`. The shim checks the file size and the original instructions, and patches nothing if
they differ. All patches are in memory.

- Only the main thread may draw. It waits in `pthread_cond_wait` in its message loop, so the shim wraps that one call.
- `netapp` redraws its NET menu whenever the display processor asks. While a track is shown, that redraw is skipped.
- `netapp` restarts all scrolling lines when one of them changes, and the playing time changes every second. That restart is skipped within a track.
- The names in the NET menu sit in the display processor's own firmware. `netapp` can put a text over the menu, as it does for "Connecting...".
  That is how "Sendspin" appears where Pandora is.
- With a text over it, the display processor stops browsing and gives the buttons to `netapp`, which cannot move that cursor. So at the first
  button the shim removes the text and sends the same button again over eISCP (`NTCDOWN` and so on).

Pandora's entry opens as service 04. The player sees that over eISCP and asks the server to play.

## Known limits

- One firmware version, one receiver tested.
- After a restart the measured DSP buffer can differ by about 9 ms, which may shift the sync a little.
- At boot the player can start before `/dev/urandom` exists. It then stops and tries again after 3 seconds.
- `/tmp/avr/player.log` and `display.log` are in RAM and gone after a power cycle.
