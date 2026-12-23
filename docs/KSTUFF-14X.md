# The 14.x kstuff test build

Firmware 14.00 and 14.10 need a different kstuff, because the usual hooks no longer work there. mja00 is writing it on the
[feat/14.00-no-tf](https://github.com/mja00/kstuff-ng/tree/feat/14.00-no-tf) branch of kstuff-ng
([draft pull request](https://github.com/EchoStretch/kstuff-ng/pull/90)). It has no ready-made download, so PS5-Tools
offers a build of that source, unchanged, as a
[test release](https://github.com/maxjivi05/kstuff-ng/releases/tag/v1.05-14x.1) with its full source.

| | |
| --- | --- |
| Source | `mja00/kstuff-ng` commit `bcf43ccd1191b6a1841dfafe354d769df3363785` |
| Options | `KSTUFF_KELF_NO_TF=1 FPKG_FW_14_PLUS=1 KSTUFF_FPKG_P2=1 KSTUFF_FSELF_P3=1 KSTUFF_FSELF_P3_NOXO=1` |
| Tools | clang 19, nasm 2.16.01, yasm 1.3.0, ps5-payload-sdk v0.50, SQLite 3.46.1 |
| SHA-256 | `16a1488c40f6fb0fcadd1821a35422f8eba65f502a6a0348bdce0a61681122fd` |

Two builds of the same source gave the same file. `KSTUFF_FSELF_P3_NOXO=1` is the fix for games
that freeze the console while loading. It was off by default in that commit. The next commit only turns the same five
options on by default and changes how one part is linked, so it changes nothing here. Two later
commits, of 23 December 2026, help Wine-based programs start on 14.x and are not in this build.

## What works, from public reports

- Installing FPKGs on 14.00 and 14.10.
- Starting some games and apps. An older commit started an app for a 14.00 and a 14.10 tester, and failed with CE-100096-6
  for another on 14.10.
- Starting games. A 14.00 owner [reported](https://github.com/EchoStretch/kstuff-ng/pull/90) that GTA VI and Demon's
  Souls run with their own build of the same commit and options, plus logging. Demon's Souls also needed a
  [fix outside kstuff](https://github.com/drakmor/pgo_stub/issues/3). A 14.10 owner
  [played Iron Lung](https://github.com/EchoStretch/kstuff-ng/issues/89) from an FPKG with an older commit and a small
  patch of their own.
- With older commits some games froze the console, and only holding the power button helped.

PS5-Tools' own developers have no 14.x console, and no owner has reported on this exact file yet.

It is only for 14.00 and 14.10. The source also has kernel addresses for 14.20, 14.22 and 14.23, but its FPKG support
stops at 14.10, so there is no usable kstuff for those yet.

This build leaves out the extra crypto hook that [TLG's 14.10 build](https://github.com/thelogicalgate/PS5-TLG-Jailbreak)
has for fake packages, so some packages may start only with that one. TLG's build does not have the freeze fix.
