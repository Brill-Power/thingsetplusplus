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

## As the least important part of an application

With `load.conf` no thread is cooperative, and a thread of the highest priority keeps
the processor to itself for 3 ms in every 10 ms, as the threads of an application that
matter more than its communication do. The tests and the transport have to work
without the processor meanwhile. It can be combined with user mode:

```
west build -b <board> -- "-DEXTRA_CONF_FILE=userspace.conf;load.conf"
```

The controller is in loopback mode, so the node that sends is held up together with
the node that receives: frames that arrive while the receiver cannot run are not part
of what these tests cover.

