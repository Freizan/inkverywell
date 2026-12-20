## Summary

- What changed and why?

## Validation

- [ ] `tools/check.sh fast` passes (host lint, strict compile, tests under ASan/UBSan)
- [ ] Cross-build verified with `tools/check.sh package common` and/or `tools/check.sh package pw4`
- [ ] ShellCheck warnings are clean (`tools/check.sh lint`)
- [ ] Fileserver parser changes were fuzzed or covered by `src/test/fileserver.sh` when relevant
- [ ] No external URLs were added to `src/fileserver/web`

## Kindle impact

- **PW3 / PW4:** does this change shared code, PW3-only behavior, PW4-only behavior, or the PW4 release marker/display policy?
- **Real hardware tested:** yes / no / not available
  - If yes: model, firmware version, edition (`common`/`pw4`), and what was tested.
  - If no: say explicitly that validation was host tests / cross-build only.
- **Risks / migration:** any changes to boot flags (`BOOT_OWN`, exit codes 10–13), userstore files, config keys, or release packaging?

## Checklist

- [ ] I did not claim hardware validation that was not performed.
- [ ] Tests were not weakened or sanitizers disabled to make a failure pass.
- [ ] User-facing docs (`README.md`, `docs/architecture.md`, `SECURITY.md`) were updated if behavior or limits changed.
