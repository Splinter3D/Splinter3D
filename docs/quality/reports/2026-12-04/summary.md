# Static analysis report: 2026-12-04

|  |  |
| --- | --- |
| Commit | `717da84` on `feat/code-quality-baseline` |
| Tools | clang-tidy (Homebrew LLVM version 23.1.7), cppcheck (Cppcheck 2.22.0) |
| Configuration | `.clang-tidy` + cppcheck options, hash `daae5742a781b48a` |
| Scope | `src/`: 74 translation units, 13015 lines of code |
| Not analysed | none |

## Overview

| Indicator | Value |
| --- | --- |
| Findings | 495 |
| Findings per 1,000 lines of code | 38.03 |
| Functions above the complexity or size thresholds | 12 |
| Findings from clang-tidy | 437 |
| Findings from cppcheck | 58 |

## By layer

| Layer | Lines of code | Findings | Per 1,000 lines |
| --- | --- | --- | --- |
| `application/` | 1896 | 104 | 54.85 |
| `platform/` | 2934 | 152 | 51.81 |
| `geometry/` | 1149 | 54 | 47.0 |
| `app/` | 391 | 16 | 40.92 |
| `ui/` | 6290 | 163 | 25.91 |
| `core/` | 309 | 6 | 19.42 |
| `rendering/` | 46 | 0 | 0.0 |

## By category

| Category | Findings |
| --- | --- |
| modernize | 132 |
| bugprone | 81 |
| readability | 79 |
| cppcoreguidelines | 63 |
| misc | 48 |
| cppcheck style | 40 |
| performance | 34 |
| cppcheck performance | 10 |
| cppcheck warning | 8 |

## Most frequent checks (top 30)

| Check | Findings |
| --- | --- |
| `clang-tidy:bugprone-signed-bitwise` | 47 |
| `clang-tidy:modernize-use-scoped-lock` | 47 |
| `clang-tidy:modernize-use-ranges` | 44 |
| `clang-tidy:misc-const-correctness` | 43 |
| `clang-tidy:cppcoreguidelines-special-member-functions` | 28 |
| `clang-tidy:modernize-concat-nested-namespaces` | 21 |
| `cppcheck:useStlAlgorithm` | 16 |
| `clang-tidy:bugprone-empty-catch` | 14 |
| `clang-tidy:performance-unnecessary-value-param` | 13 |
| `clang-tidy:readability-implicit-bool-conversion` | 12 |
| `cppcheck:shadowFunction` | 12 |
| `clang-tidy:readability-function-size` | 12 |
| `clang-tidy:readability-redundant-lambda-parameter-list` | 11 |
| `clang-tidy:performance-enum-size` | 10 |
| `clang-tidy:cppcoreguidelines-avoid-c-arrays` | 10 |
| `clang-tidy:bugprone-exception-escape` | 9 |
| `clang-tidy:modernize-return-braced-init-list` | 8 |
| `cppcheck:passedByValue` | 7 |
| `clang-tidy:readability-function-cognitive-complexity` | 7 |
| `clang-tidy:cppcoreguidelines-prefer-member-initializer` | 7 |
| `clang-tidy:readability-convert-member-functions-to-static` | 6 |
| `clang-tidy:readability-named-parameter` | 6 |
| `clang-tidy:bugprone-unchecked-optional-access` | 6 |
| `clang-tidy:cppcoreguidelines-pro-type-reinterpret-cast` | 6 |
| `clang-tidy:readability-qualified-auto` | 6 |
| `cppcheck:functionStatic` | 5 |
| `clang-tidy:modernize-use-starts-ends-with` | 5 |
| `clang-tidy:readability-isolate-declaration` | 5 |
| `clang-tidy:readability-redundant-qualified-alias` | 4 |
| `clang-tidy:cppcoreguidelines-use-enum-class` | 3 |

## Functions above the thresholds

| Location | Finding |
| --- | --- |
| `src/application/tasks/task_manager.cpp:260` | function '_schedule' exceeds recommended size/complexity thresholds |
| `src/application/tasks/task_manager.cpp:313` | function '_start' has cognitive complexity of 31 (threshold 25); function '_start' exceeds recommended size/complexity thresholds |
| `src/application/workflow/batch_runner.cpp:90` | function 'run' has cognitive complexity of 37 (threshold 25); function 'run' exceeds recommended size/complexity thresholds |
| `src/geometry/occt/mesh_pick_index.cpp:179` | function 'intersect' has cognitive complexity of 32 (threshold 25); function 'intersect' exceeds recommended size/complexity thresholds |
| `src/geometry/occt/stl_reader.cpp:340` | function 'readBinarySTL' has cognitive complexity of 64 (threshold 25); function 'readBinarySTL' exceeds recommended size/complexity thresholds |
| `src/platform/locale/locale_manager.cpp:65` | function 'loadTranslations' exceeds recommended size/complexity thresholds |
| `src/platform/telemetry/telemetry.cpp:250` | function 'flush' has cognitive complexity of 51 (threshold 25); function 'flush' exceeds recommended size/complexity thresholds |
| `src/ui/framework/occt/model_viewer_panel.cpp:1434` | function 'setTransform' exceeds recommended size/complexity thresholds |
| `src/ui/panels/settings_panel/settings_panel.cpp:131` | function 'addSetting' has cognitive complexity of 26 (threshold 25); function 'addSetting' exceeds recommended size/complexity thresholds |
| `src/ui/toolbars/transform_toolbar/transform_toolbar.cpp:365` | function 'MakeFieldsPanel' exceeds recommended size/complexity thresholds |
| `src/ui/windows/main_window/main_window.cpp:144` | function 'InitPanels' exceeds recommended size/complexity thresholds |
| `src/ui/windows/main_window/main_window.cpp:217` | function 'BindEvents' has cognitive complexity of 60 (threshold 25); function 'BindEvents' exceeds recommended size/complexity thresholds |

## Files

- `findings.json`: every finding (tool, file, line, check, severity, message).
- `metrics.json`: the numbers above, with the setup they were measured with.
- `clang-tidy.txt`, `cppcheck.xml`: raw tool output.

Reproduce with `python3 scripts/quality-report.py` (see `docs/quality/README.md`).
