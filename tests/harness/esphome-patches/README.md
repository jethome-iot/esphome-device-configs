# ESPHome patches for the test suites

The `Unit tests` job runs the suites on an ESPHome patched with the files here.
`python tests/patch_esphome.py apply` patches the ESPHome installed in the Python running it.
`manifest.json` names the ESPHome version the patches are for and the SHA-256 of every file they
touch, before and after. The script patches only those exact files, checks the result before
writing anything, and skips files that are already patched. Any other version or file content
stops it with an error.

## `registry-url.patch`

Written here for #481, against ESPHome 2026.11.0 (tag `2026.11.0`, commit
`1feda1bcaa861a5f2e933f2c65d599e44f4b132b`). It changes `esphome/platformio/registry.py`,
`library.py`, `runner.py` and `prefetch.py`.

It lets `ESPHOME_PLATFORMIO_REGISTRY_URL` replace the PlatformIO registry's API with a mirror.
The value is a bare origin, `https://host[:port]`. A mirror rewrites the download URLs in its
answers to itself, so the downloads follow it. With the variable set:

- ESPHome's library resolver, its tool lookup, and PlatformIO's own registry client in
  `pio run` and the prefetch ask the mirror alone, with no fallback to the registry;
- PlatformIO's download lookups retry nowhere but the host their URL names;
- a value with a path, a query or credentials stops the build with an error naming the variable.

PlatformIO's hour-long cache of registry answers does not tell the mirror's from the
registry's: after a switch it serves the previous source's answers until they expire (#483).

Unset, ESPHome behaves as it does unpatched. The job sets it to the internal mirror on cr:
see [TESTING.md](../../../doc/TESTING.md#through-the-registry-mirror).

The same change is to be offered upstream; the patch goes once a pinned ESPHome carries it.
