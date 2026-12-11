# Zephyr Client/Server Unit Tests

Tests for Zephyr CAN client and server.

Note that the board overlays folder (`overlays`) is so named to hide it from
the Twister tests that run in CI, where SocketCAN is not available so the loopback
interface is used instead.

To run the tests using the board overlays, run:

```
west build -b native_sim/native/64 --extra-dtc-overlay overlays/native_sim_64.overlay -t run
```

## User mode

With `userspace.conf` the tests, the threads they start and the threads of the
transport all run in user mode (`CONFIG_USERSPACE`), on targets that have one. The
native targets do not.

```
west build -b qemu_x86 -- -DEXTRA_CONF_FILE=userspace.conf
```

The emulated machines catch less than a microcontroller with a memory protection unit
does: there, a user thread that reaches into the stack of another is stopped.

