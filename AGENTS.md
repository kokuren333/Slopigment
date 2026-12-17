# Slopigment contributor instructions

Read [CONTRIBUTING.md](CONTRIBUTING.md) and [the requirements](docs/ROADMAP.ja.md) before editing. Report the requirement ID, base commit, scope, shared interfaces and dependencies. Work in your own checkout and branch. Submit a PR against main. Maintainers handle integration and releases.

Windows x64 with MSVC is mandatory. Keep shared code portable C++20. Use one incremental build directory per toolchain and checkout, build affected targets and run focused offline tests. In the PR, give exact commands, results and unverified areas. Check the Windows job before merge. Never claim hardware validation from mock tests.

Keep drawing and saving offline. Preserve original artwork, explicit consent, preview and undo. Use synthetic fixtures. Do not send artwork or call paid services in tests. Do not commit local settings, credentials, private notes, generated builds or third-party assets without redistribution rights. Update user docs and operation coverage with behavior changes.
