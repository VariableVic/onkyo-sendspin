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

`e2e` ends with `FAIL ... first difference`. That is expected: the pretended DSP has a clock that is 100 ppm off, so the player corrects it.
What counts is `missing at start 0` and `DSP ran dry 0 times`.

The tests cannot show how the receiver's display processor and DSP react. For changes there, only a real receiver will do.
