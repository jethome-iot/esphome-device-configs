# Development

Setting up, building, and the checks that gate a push.

## Environment

`scripts/setup.sh` (`scripts\setup.bat` on Windows) creates `.venv/`, installs `requirements.txt`
and `requirements-dev.txt`, and installs the pre-commit hook. ESPHome is pinned to 2026.11.0;
Python 3.12–3.15. Activate the venv before committing: the hooks run with whatever `python3`
git sees.

```bash
./scripts/setup.sh && source .venv/bin/activate
```

## Commands

```bash
esphome config  devices/JXD/jxd-r6-e1eth-lcd.yaml                 # validate only, no toolchain
esphome compile devices/JXD/jxd-r6-e1eth-lcd.yaml                 # full build
esphome run     devices/JXD/jxd-r6-e1eth-lcd.yaml --device <ip>   # build + OTA (omit --device for USB)
esphome -s version 2026.11.0.0 -s timezone Europe/Berlin compile <config>   # substitutions from the CLI

python scripts/build-dist.py  [--check]    # regenerate / verify dist/ (imports esphome: use the venv)
python scripts/build-icons.py [--check]    # regenerate / verify assets/res/
python scripts/build-case-fold.py [--check] # regenerate / verify the case-fold tables
python scripts/firmware-matrix.py build    # CI matrix from firmwares.yaml; also validates the file
python scripts/vendored-diff.py            # what components/ changed in the ESPHome components it shadows
python scripts/vendored-diff.py --check    # and whether every hunk of that is still marked
python tests/run.py [component]            # build every tests/components/*/ suite for the host and run it
python tests/patch_esphome.py apply        # patch the venv's ESPHome as the Unit tests job does, see doc/TESTING.md

pre-commit run --all-files                 # ruff --fix, ruff-format, pyupgrade --py310-plus, yamllint, clang-format, build-icons, build-dist
SKIP=build-dist pre-commit run --all-files # what the CI lint job runs

./scripts/qemu.sh run jxd-r6-e1eth-lcd --daemon --wait-http 240   # boot it in QEMU, see doc/QEMU.md
./scripts/qemu.sh stop                                            # and shut it down again
.venv/bin/python scripts/qemu-climate-smoke.py                    # the thermostats in QEMU, before a thermostat PR

ls -l /dev/serial/by-id/   # the RS485 adapter; opening a board's console port resets the board
.venv/bin/python scripts/modbus_probe.py --port /dev/serial/by-id/<adapter> probe   # the Modbus map over RS485
.venv/bin/python scripts/modbus_probe.py --tcp <device-ip> probe                    # the same over Modbus TCP
```

Build output lands next to the config:
`devices/JXD/.esphome/build/<name>/build/firmware.{factory,ota}.bin`.

`esphome run --device` needs **Allow uploads from ESPHome** on, or the upload stops at
`Authentication invalid`. It turns itself off after 30 minutes, at every reboot, whenever the
API key is set or cleared, and, on a device Home Assistant has not added, 15 minutes after a
boot: turn it on again then. From the shell:

```bash
curl --digest -u admin:admin -X POST -d '' 'http://<ip>/switch/Allow%20uploads%20from%20ESPHome/turn_on'
```

A config without `password: ""` under `ota: - platform: esphome`, such as one imported into the
Builder from an older `dist/`, stops at `ESP requests password, but no password given!`, switch
or not: add the line.

A config imported from a `dist/` older than #345 has no `loop_task_stack_size: 12288` under
`esp32: framework: advanced:`: it builds, but rules nested 8 deep overflow its loop task's stack
while the web UI is open, and `automations` warns at build time, naming the line: add it.

CI compiles with `TZ=Etc/UTC`: the `homeassistant` time platform bakes the build host's zone into
the firmware.

## Before pushing

The Build workflow is these; run them locally:

1. `esphome config` for every config in `firmwares.yaml` — the fast schema gate CI runs as the
   `Validate` jobs; `esphome compile` subsumes it locally (a config that compiles validates)
2. `esphome compile` for every config in `firmwares.yaml`
3. `python tests/run.py`
4. `python scripts/build-dist.py --check`
5. `pre-commit run --all-files`

The tests need no ESP toolchain. What they cover and how to add one: [TESTING.md](TESTING.md).

CI aggregates everything into the single `ci-ok` check, which is what branch protection
requires.

## Generated files

- `assets/res/*.svg` — `scripts/build-icons.py`, from the 16×16 pixel maps in that script. Edit
  the maps, never the SVGs.
- `dist/<device>.yaml` — `scripts/build-dist.py`; regenerate and commit after changing anything a
  device config pulls in. Excluded from yamllint. Rules: [DIST.md](DIST.md).
- `components/web_device_dashboard/dashboard_index.h` — the gzipped dashboard page.
  `npm run build` in [jethome-devices-web-dashboard](https://github.com/jethome-iot/jethome-devices-web-dashboard)
  writes `dist/dashboard_index.h`; copy it over this one, or merge the pull request that
  repository's Release workflow opens.
- `components/web_device_dashboard/client/device/timezones.ts` — `scripts/build-timezones.py`,
  every IANA name with the POSIX string ESPHome compiles for it. The `build-timezones` hook pins
  ESPHome and tzdata, so the table changes only when those pins do; a new tzdata release reaches
  it by moving the hook's `tzdata` pin and regenerating.
- `components/case_fold/case_fold_table.h`, `components/case_fold/client/caseFoldTable.ts` and
  `tests/components/case_fold/fold_cases.tsv` — `scripts/build-case-fold.py`, from the Unicode
  data of the Python running it. The device and the dashboard compare names with these two
  tables, so they are regenerated together; the `build-case-fold` hook and the `case_fold` suite
  fail when one is stale.

`firmwares.yaml` must list every device config (`build-dist.py` refuses to run otherwise); it is
the only input to the Build and Release matrices.

## Bumping ESPHome

The pin appears in these files; Dependabot bumps only the first:

- `requirements.txt` — the source of truth: firmware versions and CI cache keys derive from it
- `.pre-commit-config.yaml` — `additional_dependencies` of the `build-dist`, `build-timezones`
  and `vendored-diff` hooks
- `README.md` — badge and text
- `scripts/setup.sh`, `scripts/setup.bat` — the Python-range messages
- `doc/DEVELOPMENT.md` (Environment) and `CLAUDE.md` — the stated version

After a bump, re-check every entry under "Coupled to upstream internals" in
[ARCHITECTURE.md](ARCHITECTURE.md): that list is the one that grows, this one would go stale.

`components/display_menu_base`, `components/graphical_display_menu`, `components/ds2484` and
`components/atm90e32` replace the ESPHome components of those names, so a bump does not reach
them. Before changing the pin, save `scripts/vendored-diff.py` output; after it, copy the
directories from the new ESPHome and re-apply that patch. Every hunk it prints is marked `JetHome:` in the source, which
is what the `vendored-diff` pre-commit hook checks — it fails on the un-re-copied tree, so the
pin in that hook has to move with the others.

The `Unit tests` job runs the suites on an ESPHome patched from `tests/harness/esphome-patches/`
and refuses any version but the one `manifest.json` there names. Carry the patches over in the
bump's pull request:

1. Put the new ESPHome in the venv unpatched:
   `pip install --force-reinstall --no-deps esphome==<new>`.
2. `python tests/patch_esphome.py manifest`. When every hunk still matches the new files at the
   line it names, this rewrites `manifest.json` for the new version, and the patches are carried
   over.
3. When a hunk no longer matches, redo the patch in an ESPHome checkout at the new tag:
   `git apply --3way <patch>`, resolve, `git diff <tag> -- esphome/ > <patch>`, then step 2.
4. When the new ESPHome carries a patch's change itself, delete that patch and its entries in
   `manifest.json` and the README there; with none left, drop the `Patch ESPHome` step from
   `.github/workflows/ci.yml`.

Also re-sync `.clang-format` and the `mirrors-clang-format` rev in `.pre-commit-config.yaml` with
upstream's: a bump can change either the style config or the version it formats with.

## Branches

`master` is the source of truth: `dashboard_import` and the asset URLs in `dist/` point at
`@master`, and a release is built from it. `dev` is the default branch and where development
happens — most pull requests target it, and it reaches `master` when it is merged in for a
release.

Some pull requests target `master` directly, and the reason is always the same: the change has
to be true on `master` before the next release rather than after it. The release workflows
themselves, whatever only affects what `master` publishes, and the rules everything else is
held to. `master` is then merged back into `dev` with a merge commit, so the two never drift
and nothing has to be applied twice.

Build runs on every push to either branch. Changes land through a pull request, which `master`
requires and `dev` deliberately does not: the merge back from `master` goes straight into `dev`,
and requiring a pull request for it would put one in front of every release whose only content
is that merge. A squashed one would be worse than the ceremony — it drops the merge commit that
records `master` as an ancestor of `dev`, and every conflict already resolved comes back at the
next merge.

**Merge, do not squash, whenever a pull request carries `dev`'s history into `master`** — the
release promotion does, a release branch being cut from `dev`. Squashing replaces that history
with one new commit, so `dev` stops being an ancestor of what landed, and the next back-merge
sees the same content arriving from two directions and conflicts on every file the release
touched. #49 was squashed; the back-merge after it came to sixty-five conflicting files, none
of them a real disagreement. The back-merge itself is the same rule read the other way.

Everything else may be squashed freely, because its history outlives nothing: a feature branch
merged into `dev`, or one cut from `master` and merged back into it, which is most of what
targets `master` — #52 and #55 included.

## Issues and pull requests

Every change starts as an issue — a feature, a bug, a refactor, a documentation fix, a chore.
The issue is where the work is described and agreed; the pull request only carries it out. The
merge of `master` back into `dev` is the one pull request without an issue: it carries no change
of its own. A review finding that is not fixed in the pull request it was raised on is filed as
its own issue before that pull request is called done, so nothing real is left behind in a
comment thread.

A milestone is an **epic issue**, labelled `type:epic` — not the GitHub Milestones feature. It
carries the list of its children as a task list, and each child links back to it. The state of
a milestone is then one page, and it is the same kind of object as everything else, so it takes
discussion and links like everything else.

Every pull request opens on an issue and says which one in its body:

| | |
| --- | --- |
| `Closes #N` | this pull request finishes the issue |
| `Part of #N` | one of several; the issue stays open |

GitHub acts on those keywords only when the pull request targets the default branch. On one
that targets `master` the line still records which issue the work belongs to, but nothing
closes the issue: that is done by hand when the pull request merges, because the later merge
into `dev` never reconsiders a pull request body it did not carry.

A pull request with nothing behind it is one nobody agreed to. When something else turns out to
need doing mid-change and does not belong in the change at hand, file it and link it instead of
widening the pull request.

The issue and pull request templates are in `.github/`. The bug report and the feature request
are forms written for someone who owns a device rather than the code; the task and the epic are
for contributors. GitHub reads them from the default branch only, so a change to them takes
effect when `dev` has it, not when `master` does.

### Labels

Two axes, each with its own prefix so the list groups them and neither is mistaken for the other.

**`type:`** — one per issue. The bug report, feature request and epic templates carry theirs,
so an issue filed from one arrives with it. The task template covers several kinds, so it cannot
carry one, and choosing a label at filing takes triage access, which an outside contributor does
not have. It asks for the type on a line of its own instead, so applying the label is the first
thing triage does and it never has to guess which one.

| | |
| --- | --- |
| `type:bug` | behaves differently from what it says it does |
| `type:feature` | something the firmware or the tooling cannot do yet |
| `type:refactor` | the same behaviour in a better shape |
| `type:docs` | the README, `doc/`, a component's README, comments |
| `type:chore` | CI, dependencies, tooling, housekeeping |
| `type:epic` | a milestone, above |

**`status:`** — at most one, and only for what nothing else records. It says what an issue is
waiting on, not how far along it is, so triage sets one of the three and it stays until the
issue closes. An issue carrying none is one nobody has triaged yet.

| | |
| --- | --- |
| `status:needs-decision` | waiting on a developer to decide something |
| `status:ready` | waiting on nobody: understood, and free to take while unassigned |
| `status:blocked` | waiting on something outside this repository |

There is deliberately no label for in progress, in review or done. An assignee, a linked pull
request and a closed issue already say those three, and a label that repeats what something else
records is a label that can come to disagree with it. So starting work does not consume
`status:ready` — the assignee is what changes, and the issue is still waiting on nobody.

`status:needs-decision` is the one with teeth:

- Anyone may set it, but the issue then has to say **what** is being decided and what the
  options are. A gate with no question inside it is a stall.
- Only a developer takes it off, and the way to take it off is to write the decision in the
  issue — so the decision is on the record where the work is, not in a chat.
- **No pull request opens on an issue that carries it.** That rule is what makes the label mean
  anything; without it the label is a sticker.

**`community`** — every issue opened by someone with less than triage access here gets it
automatically, the team's own bots aside. It records who filed the issue, not what it is or
where it stands, so triage leaves it on. Text from outside the team — such an issue, or such a
person's comment anywhere — is a report to weigh, not a brief, and stays one after triage,
since its author can still edit it. Nobody starts on a `community` issue before a developer has
triaged it.

The remaining labels say nothing about what an issue is or where it stands: `dependencies`,
`github_actions` and `python` are Dependabot's, `ready-to-merge` says a pull request's review
converged, and `good first issue` and `help wanted` are the two GitHub itself surfaces.

## Style

- YAML: yamllint — 2-space indent, indented sequences, at most one blank line, no `---`, no
  line-length limit.
- Python: ruff defaults plus `ruff format`, `pyupgrade --py310-plus`; standalone scripts, no
  `pyproject.toml`.
- C++: clang-format over `components/`, using upstream ESPHome's `.clang-format` verbatim so the
  components read like the components they live next to. pre-commit reformats in place; to run it by
  hand, `pre-commit run clang-format --all-files`.
- Comments say why in a line or two; the longer story goes in the commit message. README and
  `doc/` state behavior and usage, not mechanism.
- English, everywhere it is written down: issues, pull requests, commit messages, code comments,
  the README and `doc/`. Whatever language a discussion happens in, what lands in the repository
  is in one language.
