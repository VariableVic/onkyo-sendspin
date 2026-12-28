# Tests

They run on a Linux machine you reach over ssh, never on the receiver. It needs `python3`, `busybox`, `unshare` and `qemu-arm`.

```sh
TEST_HOST=<machine> QEMU=<path of qemu-arm> tests/run.sh <onkyo-lib> install shim
```

| Test | What it checks |
|---|---|
| `install` | installer and start script in a sandbox: refusals, damaged downloads, updates, crashes, switching off, uninstall |
| `shim` | samples arrive bit for bit with a stand-in for Onkyo's sound library; busy, takeover, exceptions |
| `display <netapp>` | Onkyo's real drawing code under qemu. Needs the `netapp` of your own receiver |
| `e2e` | a real Sendspin server to player to shim. Needs Python with `aiosendspin` 14 and `numpy` (`PY=path`) |

`e2e` runs five cases at 44.1 kHz, against a pretended DSP whose clock is off:

| Case | Expected |
|---|---|
| alone, 15 ppm off | every sample unchanged |
| alone, 900 ppm off | every sample unchanged |
| joins a group halfway | unchanged until then, corrected after it |
| `-s` | corrected all the time |
| output delay changed while alone | one jump of that size, the rest unchanged |

The tests cannot show how the receiver's display processor and DSP react. For changes there, only a real receiver will do.
