# Zephyr Persistence Unit Tests

Tests for Zephyr EEPROM persistence.

These target `native_posix(_64)`, not `native_sim(_64)`, because I
was having some trouble getting the EEPROM emulation to actually work.

With `-DEXTRA_CONF_FILE=userspace.conf` the same tests run in a user-mode
thread, on `qemu_x86` and on the STM32H735G-DK (with a simulated EEPROM, as
the board has none). The thread is given access to the EEPROM device before
it leaves supervisor mode; persistence needs nothing else.
