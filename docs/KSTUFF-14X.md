# The 14.x kstuff test build

Firmware 14.00 and 14.10 need a different kstuff, because the usual hooks no longer work there. mja00 is writing it on the
[feat/14.00-no-tf](https://github.com/mja00/kstuff-ng/tree/feat/14.00-no-tf) branch of kstuff-ng
([draft pull request](https://github.com/EchoStretch/kstuff-ng/pull/90)). PS5-Tools offers mja00's own automated build of it,
unchanged, as a [test release](https://github.com/maxjivi05/kstuff-ng/releases/tag/v1.05-14x.2) with its full source.

| | |
| --- | --- |
| Source | `mja00/kstuff-ng` commit `9a2cf0a67a3603828f8aad3544508b1e9f3eba13` |
| Options | `KSTUFF_KELF_NO_TF=1 FPKG_FW_14_PLUS=1 KSTUFF_FPKG_P2=1 KSTUFF_FSELF_P3=1 KSTUFF_FSELF_P3_NOXO=1` (its defaults) |
| Tools | clang 18.1.3, nasm 2.16.01, yasm 1.3.0, ps5-payload-sdk `dfcd88c`, SQLite 3.46.1 |
| SHA-256 | `e2006443c0db7ee1bd2a1d96b28b059fe0cada67c98c91ef4c8bc22745a3f01f` |

We rebuilt the same source with the same tools. The result has the same size, and the remaining differences come from the
order files are linked in and the revision of the GCC package.

## New since the first test build

- A crash while kstuff loads on a busy console is fixed, and so is a possible crash when a program changes memory
  protection. Both fixes come from reading the code and have no console result yet.
- Fake packages mount and unmount correctly, with fixes from
  [TLG's 14.10 build](https://github.com/thelogicalgate/PS5-TLG-Jailbreak). A PS4 package that failed with CE-100096-6
  starts on 14.00.
- Fake licences are accepted, where games stopped with CE-100002-3.
- A game whose trophy data can't be installed still starts, instead of failing with `0x80a4000c`. mja00 checked this on
  14.00, not on 14.10.
- Wine-based programs start.

## What works, from public reports

- Installing FPKGs on 14.00 and 14.10.
- Starting some games and apps. An older commit started an app for a 14.00 and a 14.10 tester, and failed with CE-100096-6
  for another on 14.10.
- Starting games. A 14.00 owner [reported](https://github.com/EchoStretch/kstuff-ng/pull/90) that GTA VI and Demon's
  Souls run with their own build of the first test build's source, plus logging. Demon's Souls also needed a
  [fix outside kstuff](https://github.com/drakmor/pgo_stub/issues/3). A 14.10 owner
  [played Iron Lung](https://github.com/EchoStretch/kstuff-ng/issues/89) from an FPKG with an older commit and a small
  patch of their own.
- With older commits some games froze the console, and only holding the power button helped.

## What doesn't work

- A game whose licence has expired doesn't start.
- Rest mode with a suspended game [can hang the console](https://github.com/mja00/kstuff-ng/issues/6) on 14.10.

PS5-Tools' own developers have no 14.x console, and no owner has reported on this exact file yet.

It is only for 14.00 and 14.10. The source also covers FPKGs on 14.20 and 14.23, but PS5-Tools doesn't offer it there:
some owners [can't install the FPKG patch](https://github.com/Fenix46/kstuff-ng-14.23/issues/1), and for others
[bought games stop starting](https://github.com/Fenix46/kstuff-ng-14.23/issues/5). 14.22 has no FPKG support in it.
