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

## On a bus between two controllers

With `two_controllers.conf` the server is on a CAN controller of its own, wired to that
of the client, and neither controller talks to itself: frames are acknowledged by the
other node, and a controller hands a received frame to the first of its filters that
matches. It needs a board with two controllers, an overlay that names the second (see
`boards/stm32h735g_disco.overlay`, which also says what to wire), and the wiring. It can
be combined with the other two:

```
west build -b stm32h735g_disco -- "-DEXTRA_CONF_FILE=two_controllers.conf;userspace.conf;load.conf"
```

Both nodes are on the same processor, so a thread that keeps it busy still holds up the
node that sends together with the node that receives.

