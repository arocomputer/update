# Security

`update` installs software, so a bug in it can let someone else's code onto a machine.
Please report vulnerabilities privately through
[GitHub's security advisories](https://github.com/arocomputer/update/security/advisories/new),
not in public issues.

What `update` promises is listed under "Guarantees" in README.md. Anything that breaks one
of those, such as installing an unsigned, tampered, older or other program's release, is a
vulnerability.

update's own releases are signed with this key, built into `update self` (`c/cli/main.c`):

```
key ed25519:Vy/1MiTSq0bulmFoyGqoz5jASjevL4LhLsYeXeu4YVA=
```
