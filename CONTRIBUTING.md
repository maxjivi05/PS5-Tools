# Contributing

Thanks for helping. A few house rules keep the code base consistent.

## Ground rules

* **No code comments**, in any language or file type. Name things so the code explains itself. `make check` enforces
  this.
* **Every user-visible string is a translation key.** Add the key to `web/i18n/en.json` and to every other locale in
  the same change. `make check` fails on missing, extra or untranslated keys and on placeholder mismatches.
* **Reuse before adding.** Dialogs, cards, rows, menus and buttons come from `web/js/ui.js`; shared actions live in
  `web/js/flows.js`. Menu items are gated with `when(ctx)` instead of separate copies of a screen.
* **Nothing slow on request threads.** Network and disk-heavy work goes through `jobs_submit` (`src/core/jobs.h`).
  Cloud work uses the cloud lane so token refreshes never race.
* **Credit outside code and research** in `web/credits.json`, then run `python3 tools/gen_credits.py`. The list is
  sorted A to Z automatically.

## Development loop

```bash
make test
```

```bash
make check
```

To try the UI on a desktop, build with `make TARGET=host` and run `PS5T_ROOT=<folder> build/host/ps5-tools`.
`<folder>` stands in for the console root (`user/home/<uid>/...`, `data/...`).

The end-to-end test starts the real binary. Run it in a sandbox or a throwaway container if you are unsure about local
changes.

## Pull requests

* One topic per pull request, with a short description of what changed and how you tested it.
* Console-specific changes need a note on firmware and model you tested on.
* Link related issues with `Fixes #123`.
