# The partition table and jetcontrol-cpp

For developers. Owners are told only what a board on an older firmware needs (README, "Moving
from 2026.11 or earlier").

The firmware builds on the 16 MB partition table of jetcontrol-cpp, JetHome's other firmware for
the same boards, so a board flashed with this one can take jetcontrol-cpp by an update over the
network. ESP-IDF cannot change a partition table by OTA, so the table is fixed for the life of a
board.

## The table

`components/jethome_partitions/jethome-16mb-ota.csv` is jetcontrol-cpp's
`devices/esp32/partitions/jethome-16mb-ota.csv`, copied byte for byte from the commit named in
`components/jethome_partitions/__init__.py`. The test suite holds the file to its SHA-256.

- It changes only when jetcontrol-cpp changes it. Copy the file, then update the commit and the
  hash together.
- Never edit it here. A table that differs from jetcontrol-cpp's breaks the move to it, and a
  board already flashed keeps whichever table it got.

The component also builds the bootloader and the app with the table at `0xE000`
(`CONFIG_PARTITION_TABLE_OFFSET`). An app built for another offset finds no partitions on these
boards.

The component refuses three configs:

- an `esp32: partitions:` of its own;
- a flash size other than 16MB;
- a `CONFIG_PARTITION_TABLE_OFFSET` other than `0xE000` in `sdkconfig_options`.

`dist/` and the ESPHome Builder build on the same table, because the Builder clones the component,
CSV included.

| Row | Offset | Size | Used by this firmware |
|---|---|---|---|
| `nvs` | `0x10000` | 128 KB | ESPHome's preferences |
| `otadata` | `0x30000` | 8 KB | the boot slot |
| `ota_0`, `ota_1` | `0x40000`, `0x540000` | 5 MB each | the app |
| `jc_store` | `0xA40000` | 4 MB | `user_storage`, LittleFS at `/littlefs` |
| `nvs_key`, `phy_init`, `esp_secure_cert`, `fctry`, `coredump`, `jc_hist`, `jc_nvs` | | | not used |

`littlefs_storage` finds its partition by label, whatever the subtype, so the volume sits on
`jc_store` (subtype `0x4A`). With a fixed table it adds no row of its own: `partition_size` is a
configuration error, and `partition_label` must name `jc_store`, the row jetcontrol-cpp keeps its
record store in.

## Boards on the older table

Firmware 2026.11.0.0 and earlier built on ESPHome's default table, at `0x8000`. Such a board
keeps that table until a USB flash. When it installs a build on this table over the network:

- the new image stops at its first lookup of a partition (`assert … esp_ota_get_running_partition`);
- the bootloader returns the previous firmware;
- the update is offered again, and each install goes the same way.

There is no hang and no boot loop (#366, checked in QEMU). One USB flash of the factory image
moves the board, and preferences and files start over. Owners are told to erase the whole flash
first.

Written at `0x0` without that erase, the factory image boots too (QEMU): the bootloader reads the
new table, `nvs` comes up, and LittleFS formats `jc_store`. The rest of the flash still holds the
old firmware's bytes, `fctry`, `esp_secure_cert` and `jc_nvs` among them. A board that may later
go to jetcontrol-cpp must not carry them.

## Handing a board to jetcontrol-cpp

For internal use only. The move the other way, from jetcontrol-cpp to this firmware, is not
supported.

This firmware takes a jetcontrol-cpp app image through `/update` or ESPHome's OTA: neither checks
the image's project. The image then has to find `jc_store` blank:

| `jc_store` when jetcontrol-cpp boots | What jetcontrol-cpp does |
|---|---|
| this firmware's LittleFS | refuses the configuration store, and the image on trial rejects itself (`boot_manager.cpp`, `reject_image_without_its_store`): **the board comes back to this firmware** |
| erased whole | formats its store and runs |

So the move works only with `jc_store` erased first. A LittleFS format does not erase the region:
it writes the superblock pair and leaves the rest as it was.

The switch **Erase storage on the next update** (`storage_erase`, `features/storage.yaml`) does
that erase. To hand a board over:

1. Turn the switch on: on the dashboard's Entities screen, or in Home Assistant once the entity
   is enabled there (it is disabled by default).
2. Upload the jetcontrol-cpp app image through `/update` (the dashboard's firmware upload).

Once the image is written and set to boot, the file API takes no new request. At the reboot,
after the settings and the thermostats have flushed what they held, the firmware stops its web
server, which waits for a file request still running, then erases `jc_store` in 64 KB blocks and
logs how many bytes it erased and how long that took. jetcontrol-cpp then finds the region blank
and formats its store.

- A failed or aborted upload erases nothing, and the switch stays on.
- An erase that stops part way logs why. jetcontrol-cpp then finds the region neither blank nor a
  store of its own, refuses it and goes back, and this firmware formats the partition.
- The switch is off at every boot and goes off once it has fired; turning it off withdraws the
  request. It never turns itself off on a timer.
- If the new image does not stay and the bootloader brings this firmware back, the firmware
  formats the blank partition and comes up with empty files. Preferences in `nvs` are untouched.

The time the erase takes on a board is not measured yet. It is the time between the end of the
upload and the reboot.

## Boards of the old dev line

Boards flashed with the old firmware's 1.1.0-dev line after 2026-08-20 carry an August revision of
jetcontrol-cpp's table: the same rows up to `0xA40000`, a LittleFS row `fsdata` where `jc_store`
is now, and nothing after it. That table has no `jc_store`, `coredump`, `jc_hist` or `jc_nvs`.
No update over the network can add them, so such a board reaches jetcontrol-cpp only by a USB
flash.

Such a board moves to this firmware the same way: a USB flash of the factory image after a full
erase (README, "Moving from 2026.11 or earlier"). This firmware does not mount `fsdata` and carries
nothing over from the old firmware's files or NVS (#385).

## Running jetcontrol-cpp in QEMU

A `devices/esp32/jxd-e1-d6-r6-config` image from jetcontrol-cpp boots in the JetHome QEMU build
with three changes:

- **Flash on two lines.** Build it with `CONFIG_ESPTOOLPY_FLASHMODE_DIO`, as jetcontrol-cpp's own
  emulator image does: on four lines its flash driver asserts at start.
- **An eFuse MAC.** jetcontrol-cpp refuses to run without an identity. Attach a 124-byte eFuse
  file whose `BLK0` carries a factory MAC and its CRC8: `-drive file=efuse.bin,if=none,format=raw,id=efuse`
  and `-global driver=nvram.esp32.efuse,property=drive,value=efuse`.
- **No hardware watchdogs.** `-global driver=timer.esp32.timg,property=wdt_disable,value=true`:
  the first format of its store outlasts the task watchdog in emulation.

QEMU has no D6 relay board, so its composition fails and an image on trial goes back to the one
before it. Its store is decided before that, which is what the emulator can show.
