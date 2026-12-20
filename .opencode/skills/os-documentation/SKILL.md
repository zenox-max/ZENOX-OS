---
name: os-documentation
description: Engineering documentation for ZenoxOS. Covers architecture docs, API references, ADRs, status reports, user guides and the honest evidence taxonomy (verified, proposed, experimental, simulated). Use when documenting a subsystem, recording a decision, or reporting implementation status.
---

# ZenoxOS Documentation Engineering

Documentation is how ZenoxOS keeps its claims honest. The project directive is
explicit: theoretical functionality must never be presented as working
software. Docs are part of the engineering, not marketing.

## Engineering responsibilities

- Maintain architecture documentation, API references and design decisions.
- Maintain `PROJECT_STATUS.md`: completed, in progress, pending, known bugs,
  build status, test results and dependencies.
- Enforce the evidence taxonomy for every feature claim.
- Write and maintain user-facing guides once the system has users.
- Keep docs in sync with code changes in the same commit.
- Own the documentation structure: tutorials, how-to guides, reference and
  explanation (Diátaxis).
- Ensure documentation builds and links resolve.

## When this skill activates

- A subsystem changes behavior or API.
- A design decision is made (record an ADR).
- A milestone is completed or blocked.
- A compatibility or hardware claim is added.
- Release notes, README or developer guide updates.

## Required technical knowledge

- Diátaxis: tutorials, how-to, reference, explanation - different audiences.
- ADR format: context, decision, status, consequences.
- API documentation from headers (Doxygen-style or Markdown tables).
- Versioned docs, changelogs, semantic versioning of documented interfaces.
- Diagramming (Mermaid, ASCII) and the limits of screenshots as evidence.
- Link checking, spell checking, docs-as-code workflows.
- The four evidence labels:
  - **verified** - built and tested, with reproducible evidence.
  - **proposed** - designed, not implemented.
  - **experimental** - implemented but not validated broadly.
  - **simulated** - a mock or UI placeholder, never a real capability.

## Recommended workflow

1. Find the existing document for the topic; extend it instead of creating
   another source of truth.
2. Write the smallest accurate document: what it is, how to use it, how to
   verify it, what is missing.
3. Include working commands, paths and version numbers.
4. Label each claim with its evidence status.
5. Cross-link the related skill or subsystem.
6. Run the docs check (links, code fences, commands where feasible).

## Implementation standards

- Never describe unverified functionality as complete.
- Every architecture doc states the track (practical Linux-based distribution
  vs independent kernel research) it applies to.
- API docs match the actual headers; examples compile.
- Status entries include date, build result and test evidence.
- Known limitations are documented next to the feature, not hidden.
- No secrets, tokens, personal data or internal credentials in docs.
- Keep files focused; avoid a single giant README.

## Testing and verification

- Verify every command in a doc on a clean environment.
- Check internal links and referenced files.
- Review API docs against the headers with a diff or script.
- Require a second reader for security-sensitive documentation.
- Keep sample output current; stale output is a bug.

## Common engineering mistakes

- Aspirational docs written in the present tense as if implemented.
- Stale screenshots and outputs.
- Missing prerequisites or wrong shell syntax (PowerShell vs bash).
- Undocumented breaking changes.
- No status or version information.
- Duplicating the same information in several places.
- Giant README that mixes tutorial, reference and marketing.
- Documenting an API that does not exist yet without a clear proposed label.

## Security and performance considerations

- Do not leak secrets or personal data in examples.
- Follow responsible disclosure for vulnerabilities.
- Respect licenses of quoted material and third-party assets.
- Document performance numbers with the environment that produced them.

## Integration with other ZenoxOS components

- All skills. Each subsystem owner writes its own reference material and
  updates the status report with evidence.
- `system-integration-testing` supplies test results and artifacts.
- `os-architecture` is the top-level entry point for design docs.

## Documentation requirements

- Every doc has a purpose, audience, scope, status and last-updated date.
- Maintain an index of documents and a template for new ADRs and subsystem docs.
- `PROJECT_STATUS.md` is updated on every milestone event.
