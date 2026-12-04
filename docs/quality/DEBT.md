# Debt log

Generated on 2026-12-04 by `python3 scripts/debt-log.py` from the GitHub issues labelled [`tech-debt`](https://github.com/Splinter3D/Splinter3D/issues?q=label%3Atech-debt). Do not edit by hand: change the issues and run the script again.

## Summary

| | Items | Estimated effort (days) |
| --- | --- | --- |
| Open | 14 | 23.5 |
| Open, impact High | 2 | 5.5 |
| Open, impact Medium | 6 | 13.5 |
| Open, impact Low | 6 | 4.5 |
| Paid back (closed) | 0 | 0 |

Effort: S = half a day, M = 2 days, L = 5 days (an L is anything over 2 days).

## Open

| Issue | Debt | Area | Impact | Estimate | Origin | Opened |
| --- | --- | --- | --- | --- | --- | --- |
| [#186](https://github.com/Splinter3D/Splinter3D/issues/186) | Displaying a large model blocks the UI thread | ui | High | L | performance measurement 2026-12-04 | 2026-12-04 |
| [#187](https://github.com/Splinter3D/Splinter3D/issues/187) | Possible access to an empty optional | ui | High | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-unchecked-optional-access | 2026-12-04 |
| [#188](https://github.com/Splinter3D/Splinter3D/issues/188) | Exceptions can escape noexcept functions and lambdas | application | Medium | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-exception-escape | 2026-12-04 |
| [#189](https://github.com/Splinter3D/Splinter3D/issues/189) | Silently swallowed exceptions | application | Medium | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-empty-catch | 2026-12-04 |
| [#190](https://github.com/Splinter3D/Splinter3D/issues/190) | Functions too complex or too long | ui | Medium | L | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), readability-function-cognitive-complexity / readability-function-size | 2026-12-04 |
| [#191](https://github.com/Splinter3D/Splinter3D/issues/191) | Import uses under half of the CPU cores | geometry | Medium | M | performance measurement 2026-12-04 | 2026-12-04 |
| [#192](https://github.com/Splinter3D/Splinter3D/issues/192) | Copy and move semantics incomplete (rule of five) | application | Medium | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), cppcoreguidelines-special-member-functions | 2026-12-04 |
| [#193](https://github.com/Splinter3D/Splinter3D/issues/193) | Performance tests are not automated | tests | Medium | M | performance indicators document, 2026-12-04 | 2026-12-04 |
| [#194](https://github.com/Splinter3D/Splinter3D/issues/194) | Uninitialised members | geometry | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), cppcheck uninitMemberVarNoCtor, cppcoreguidelines-pro-type-member-init | 2026-12-04 |
| [#195](https://github.com/Splinter3D/Splinter3D/issues/195) | Parameters copied instead of passed by reference | ui | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), performance-unnecessary-value-param, cppcheck passedByValue | 2026-12-04 |
| [#196](https://github.com/Splinter3D/Splinter3D/issues/196) | Bit flags combined as signed integers | platform | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), bugprone-signed-bitwise | 2026-12-04 |
| [#197](https://github.com/Splinter3D/Splinter3D/issues/197) | Modernisation: scoped_lock, ranges, nested namespaces | platform | Low | M | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), modernize-use-scoped-lock / modernize-use-ranges / modernize-concat-nested-namespaces | 2026-12-04 |
| [#198](https://github.com/Splinter3D/Splinter3D/issues/198) | Missing const | application | Low | S | static analysis 2026-12-04 (docs/quality/reports/2026-12-04), misc-const-correctness | 2026-12-04 |
| [#199](https://github.com/Splinter3D/Splinter3D/issues/199) | Doxygen documentation gaps | docs | Low | S | `doxygen Doxyfile` warnings, 2026-12-04 | 2026-12-04 |

## Paid back

None yet.
