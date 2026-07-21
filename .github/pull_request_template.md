## Overview

Describe the user-visible or architectural change and why it is needed.

## Source and security semantics

- Candidate/work meaning affected: RPC template / pool job / projection / none
- Public network contact changed: yes / no
- Credentials, configuration, manifest, flashing, or compatibility changed: yes / no
- Mining or share submission introduced: must remain no

## Validation

List exact commands and pass/fail/not-run results. Include malformed, stale,
partial, oversized, concurrent, cleanup, and hardware paths appropriate to the
change.

## Hardware and resource evidence

Name exact board revision and provide firmware size, minimum free heap, stack
high-water marks, render duration, and smoke/soak evidence when relevant. Write
“not applicable” or “not run” rather than implying hardware validation.

## Risk areas and follow-up

Call out remaining risk, deferred work, migrations, release/partition
compatibility, and user-facing documentation updates.

## Safety checklist

- [ ] No credential, private endpoint, private key, signing material, raw dump, or unredacted support log is included.
- [ ] Source labels and block-origin wording match the available evidence.
- [ ] No silent public fallback, TLS bypass, arbitrary redirect, mining loop, fake share, or `mining.submit` was added.
- [ ] All callers and integration boundaries were reviewed.
- [ ] Public docs and tests match implemented behavior.
