# A CI check on a real PSP

`.github/workflows/psp.yml` ("on a PSP") runs the tests of the PC tool and then `tools/ci/psp_smoke.py`
against a PSP: `ping`, `info`, a screenshot, the logs, the module lists, `plugins`, `saves`, and one
200 KB file sent, read back, compared and deleted. The result is a JUnit report (`psp-smoke/junit.xml`)
and the output of every command, kept as the run's artifact.

It starts **only by hand** (Actions → "on a PSP" → Run workflow) and only on a self-hosted runner with
the label `psp`. GitHub's own machines cannot reach a PSP, so without such a runner the run waits in the
queue and does nothing.

The check does not install the plugin, does not restart the PSP and does not change `PLUGINS.TXT`. Put
the build you want checked on the PSP first (`pspdb put ...`, `pspdb reboot`).

You can run the same check without GitHub:

```
python -X utf8 tools/ci/psp_smoke.py --ip 192.168.0.156 --expect 2.15.0
```

## Setting the runner up (once, on the computer next to the PSP)

1. The computer needs Python 3.10+ (Wi-Fi needs nothing more; for USB `pip install pyusb libusb-package`), Git (with Git Bash on
   Windows: the step uses `shell: bash`), and a PSP that answers `pspdb ping` from it.
2. On GitHub: the repository → Settings → Actions → Runners → **New self-hosted runner**. Choose the
   system and follow the commands shown there (download, `config`); they contain a one-time token.
3. When `config` asks for labels, add `psp`. Keep the runner in a folder of its own.
4. Start it: `run.cmd` (Windows) or `./run.sh` when you need it, or install it as a service
   (`config.cmd --runasservice`, `sudo ./svc.sh install`) so it starts with the computer. Run it under an
   ordinary account, not an administrator.
5. Optional: Settings → Secrets and variables → Actions → Variables → `PSP_IP` = the PSP's address, so
   you do not type it at every start.

## Before you connect a runner to a public repository

A self-hosted runner executes the repository's workflows on your computer. In a public repository:

- Settings → Actions → General → "Fork pull request workflows from outside collaborators": choose
  **Require approval for all outside collaborators**. Never approve a run of a pull request that changes
  `.github/workflows/` or `tools/ci/` without reading it.
- `psp.yml` has no `pull_request` or `push` trigger on purpose. Do not add one, and do not give other
  workflows `runs-on: self-hosted`.
- The runner is safest when it is started only for the time of a check (`run.cmd`) and stopped after.

## What it does not check

A game on the screen, buttons, a restart of the PSP, the boot guard, USB. Those are in the manual checks
before a release.
