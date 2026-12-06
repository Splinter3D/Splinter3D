# Contributing to Splinter3D

Thanks for your interest! Splinter3D is a young open-source project and we want it to grow with its community: every bug report, idea, translation, documentation fix and pull request helps.

This guide explains how to propose a change and what we ask you to discuss with us first. To set up a development environment, see the [development guide](../docs/DEVELOPMENT.md).

Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## Ways to help

- **Report a bug**: open an issue with the *Bug report* template. Say what you did, what you expected and what happened, and attach your version, OS and, if you can, the model that triggers it.
- **Suggest a feature**: start in [Discussions › Ideas](https://github.com/Splinter3D/Splinter3D/discussions/categories/ideas) to shape it with others, then open an issue with the *Feature request* template.
- **Ask a question**: [Discussions › Q&A](https://github.com/Splinter3D/Splinter3D/discussions/categories/q-a). Please do not use issues for questions.
- **Translate**: the interface is in English, French, German and Spanish (`assets/locale/`). Fixing a translation or adding a language is a great first contribution.
- **Write code or docs**: pick an open issue (look for `good first issue`), or propose your own change.

## Scope of the opening

Splinter3D is MIT-licensed and the whole repository is open. Most changes can go straight to a pull request; a few areas affect every user, every release or the project's structure, so we ask you to check with us before you spend time on them.

### Open: send a pull request into `dev`

- New features and bug fixes inside the existing layers (`src/ui/`, `src/application/`, `src/geometry/`, `src/rendering/`, `src/core/`, `src/platform/` except telemetry).
- Tests, at any level.
- Translations (`assets/locale/`) and documentation.
- Performance improvements that keep the behaviour unchanged (tell us how you measured them; `platform::benchmark::measure()` is there for that).

### Discuss first: open a discussion before writing code

Open a thread in [Discussions › Proposals](https://github.com/Splinter3D/Splinter3D/discussions/categories/proposals) describing what you want to change and why. A maintainer will answer; once we agree on the direction, go ahead with the pull request and link the discussion in it.

| Area | Paths | Why |
| --- | --- | --- |
| CI, release and repository automation | `.github/` | Every release and every contributor's PR runs through it. |
| Build system and developer tooling | `scripts/`, `cmake/`, `CMakeLists.txt`, `Dockerfile`, `.pre-commit-config.yaml` | Has to keep working on Windows, macOS and Linux, x64 and arm64. |
| Telemetry | `src/platform/telemetry/`, and anything that changes what is measured or sent | Users' privacy: what is collected is published in our [privacy notice](https://perf.splinter3d.com/privacy) and must stay in step with it. |
| Architecture | the layer rules in [`src/README.md`](../src/README.md), moving code between layers, new top-level folders | The layer rules are an architecture decision ([discussion #135](https://github.com/Splinter3D/Splinter3D/discussions/135)); changing them affects the whole code base. |
| Dependencies | `vcpkg.json`, `overlay-ports/`, `triplets/`, `third_party/` | Each library adds build time, licence obligations and platforms to support. |

Like every pull request, changes there are reviewed by a maintainer (see also [`CODEOWNERS`](CODEOWNERS)). A pull request in one of these areas without a prior discussion may be closed and redirected to Discussions.

### Not open for now

- The telemetry server and dashboards (Telemetry-Backend repository).
- Releases, tags and version numbers: maintainers publish them from CI.
- Contents of `docs/quality/` and `docs/perf/`: they are Epitech requirements and may only be changed by the main contributors.

## Making a change

1. **Fork** the repository and clone your fork.
2. **Branch from `dev`** with a descriptive name: `feat/split-preview`, `fix/stl-ascii-crash`, `docs/translation-guide`. Never work on `dev` or `main` directly (the git hooks refuse it).
3. **Install the hooks** once: `scripts/bootstrap-pre-commit.sh`. They format the code and run the same checks as CI on every commit.
4. **Write the change and its tests.** Follow the layer rules in [`src/README.md`](../src/README.md) and the style enforced by clang-format. Document public headers with Doxygen comments.
5. **Run the tests**: `scripts/build.sh --tests`. All suites must pass on your machine.
6. **Commit** using [Conventional Commits](https://www.conventionalcommits.org/): `feat: add split preview`, `fix(stl): handle empty ASCII facets`, `docs: explain locale files`. The changelog and version numbers are generated from these messages, so the type matters (`feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `chore`, `ci`, `build`).
7. **Open a pull request into `dev`** and fill in the template: what changes, why, how to test it, and the related issue or discussion. Pull requests into `main` are closed automatically: `main` only receives releases from `dev` and maintainers' hotfixes.

Keep a pull request focused on one thing: a small PR is reviewed faster than a large one.

## Review

- Every pull request needs the approval of a maintainer, and all review threads must be resolved before merging.
- Pushing new commits after an approval asks for a new review.
- CI runs on your pull request: the pre-commit checks, then a build and every test suite on Windows, macOS and Linux (x64 and arm64). Both must pass before merging. For a first contribution, a maintainer has to allow the CI run first.
- If you get no answer within a week, ping us in the pull request.

## After the merge

Each merge into `dev` goes into the next release candidate (`vX.Y.Z-rc.N`), then into the next stable release. Your commit message ends up in the [changelog](../CHANGELOG.md).

## Security and conduct

- **Security issues**: never in a public issue. Follow the [security policy](SECURITY.md).
- **Code of conduct violations**: report them as explained in the [code of conduct](CODE_OF_CONDUCT.md).

For anything else, reach us in [Discussions](https://github.com/Splinter3D/Splinter3D/discussions) rather than by e-mail.
