# Debt log

Generated on 2026-12-05 by `python3 scripts/debt-log.py` from the GitHub issues labelled [`tech-debt`](https://github.com/Splinter3D/Splinter3D/issues?q=label%3Atech-debt). Do not edit by hand: change the issues and run the script again.

## Summary

| | Items | Estimated effort (days) |
| --- | --- | --- |
| Open | 5 | 16 |
| Open, impact High | 1 | 5 |
| Open, impact Medium | 4 | 11 |
| Open, impact Low | 0 | 0 |
| Paid back (closed) | 16 | 17 |

Effort: S = half a day, M = 2 days, L = 5 days (an L is anything over 2 days).

## Open

| Issue | Debt | Area | Impact | Estimate | Origin | Opened |
| --- | --- | --- | --- | --- | --- | --- |
| [#186](https://github.com/Splinter3D/Splinter3D/issues/186) | Displaying a large model blocks the UI thread | ui | High | L | performance measurement 2026-12-04 | 2026-12-04 |
| [#188](https://github.com/Splinter3D/Splinter3D/issues/188) | Exceptions can escape noexcept functions and lambdas | application | Medium | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-exception-escape | 2026-12-04 |
| [#190](https://github.com/Splinter3D/Splinter3D/issues/190) | Functions too complex or too long | ui | Medium | L | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), readability-function-cognitive-complexity / readability-function-size | 2026-12-04 |
| [#191](https://github.com/Splinter3D/Splinter3D/issues/191) | Import uses under half of the CPU cores | geometry | Medium | M | performance measurement 2026-12-04 | 2026-12-04 |
| [#193](https://github.com/Splinter3D/Splinter3D/issues/193) | Performance tests are not automated | tests | Medium | M | performance indicators document, 2026-12-04 | 2026-12-04 |

## Paid back

| Issue | Debt | Area | Impact | Estimate | Origin | Opened | Closed |
| --- | --- | --- | --- | --- | --- | --- | --- |
| [#199](https://github.com/Splinter3D/Splinter3D/issues/199) | Doxygen documentation gaps | docs | Low | S | `doxygen Doxyfile` warnings, 2026-12-04 | 2026-12-04 | 2026-12-05 |
| [#198](https://github.com/Splinter3D/Splinter3D/issues/198) | Missing const | application | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), misc-const-correctness | 2026-12-04 | 2026-12-05 |
| [#197](https://github.com/Splinter3D/Splinter3D/issues/197) | Modernisation: scoped_lock, ranges, nested namespaces | platform | Low | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), modernize-use-scoped-lock / modernize-use-ranges / modernize-concat-nested-namespaces | 2026-12-04 | 2026-12-05 |
| [#196](https://github.com/Splinter3D/Splinter3D/issues/196) | Bit flags combined as signed integers | platform | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-signed-bitwise | 2026-12-04 | 2026-12-05 |
| [#195](https://github.com/Splinter3D/Splinter3D/issues/195) | Parameters copied instead of passed by reference | ui | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), performance-unnecessary-value-param, cppcheck passedByValue | 2026-12-04 | 2026-12-05 |
| [#194](https://github.com/Splinter3D/Splinter3D/issues/194) | Uninitialised members | geometry | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), cppcheck uninitMemberVarNoCtor, cppcoreguidelines-pro-type-member-init | 2026-12-04 | 2026-12-05 |
| [#192](https://github.com/Splinter3D/Splinter3D/issues/192) | Copy and move semantics incomplete (rule of five) | application | Medium | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), cppcoreguidelines-special-member-functions | 2026-12-04 | 2026-12-05 |
| [#189](https://github.com/Splinter3D/Splinter3D/issues/189) | Silently swallowed exceptions | application | Medium | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-empty-catch | 2026-12-04 | 2026-12-05 |
| [#187](https://github.com/Splinter3D/Splinter3D/issues/187) | Possible access to an empty optional | ui | High | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-unchecked-optional-access | 2026-12-04 | 2026-12-05 |
| [#139](https://github.com/Splinter3D/Splinter3D/issues/139) | Research to upgrade the download time on vcpkg | build / CI | Medium | M | slow vcpkg dependency downloads in CI, 2026-10 (tagged retroactively 2026-12-05) | 2026-10-17 | 2026-11-12 |
| [#122](https://github.com/Splinter3D/Splinter3D/issues/122) | Feature: creating core folder | core | Low | S | architecture rework #111, 2026-08 (tagged retroactively 2026-12-05) | 2026-08-04 | 2026-09-24 |
| [#121](https://github.com/Splinter3D/Splinter3D/issues/121) | Feature: moving all geometry functionalities to geometry | geometry | Medium | M | architecture rework #111, 2026-08 (tagged retroactively 2026-12-05) | 2026-08-04 | 2026-09-24 |
| [#108](https://github.com/Splinter3D/Splinter3D/issues/108) | Doc: need some .md for scripts, and multiplatform handling | docs | Medium | S | contributor report: undocumented scripts on Windows, 2026-07 (tagged retroactively 2026-12-05) | 2026-07-25 | 2026-09-23 |
| [#61](https://github.com/Splinter3D/Splinter3D/issues/61) | Fix(CI): Update GitHub actions so they use the new build script | build / CI | Medium | S | CI workflows still on the old build script, 2026-07 (tagged retroactively 2026-12-05) | 2026-07-07 | 2026-07-09 |
| [#63](https://github.com/Splinter3D/Splinter3D/issues/63) | Feature: Replace gettext by custom translation implementation | ui | Medium | M | gettext/msgfmt toolchain dependency breaking builds and CI, 2026-07 (tagged retroactively 2026-12-05) | 2026-07-07 | 2026-07-08 |
| [#26](https://github.com/Splinter3D/Splinter3D/issues/26) | Feature: create a better install/build workflow for all OSs | build / CI | Medium | M | install/build scripts only reliable on Linux, 2026-07 (tagged retroactively 2026-12-05) | 2026-07-05 | 2026-07-07 |
