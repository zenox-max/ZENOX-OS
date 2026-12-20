---
name: universal-customization-engine
description: ZenoxOS unified customization engineering. Covers design tokens, the theme engine, layout engine, live preview, marketplace packaging, plugin sandboxing, configuration validation, migration and rollback. Use when touching appearance, themes, widgets, settings or extension packages.
---

# ZenoxOS Universal Customization Engine

Customization in ZenoxOS is a first-class subsystem, not a collection of
independent settings pages. One appearance change must propagate coherently to
every component that declares support for it - and a broken theme must never
prevent the system from booting.

## Engineering responsibilities

- Define and version the design-token schema (color, typography, spacing,
  radius, elevation, motion, sound).
- Provide the Global Appearance Manager as the single source of truth.
- Propagate changes through events or observable configuration stores.
- Implement live preview and atomic apply with rollback.
- Build the component configuration registry: each component declares what it
  supports and what it does not.
- Own the theme manifest format, validation and dependency resolution.
- Power the marketplace: packages, signatures, permissions, updates, ratings.
- Sandbox extensions and widgets.
- Provide import/export, backup and recovery of customization profiles.

## When this skill activates

- Any theme, icon, cursor, font, wallpaper or layout work.
- New UI components that must consume tokens.
- Settings pages that change appearance.
- Extension or widget packaging.
- Marketplace or theme installation.
- Configuration bugs, migrations or corrupted profiles.

## Required technical knowledge

- Design tokens and design systems; semantic vs raw tokens.
- JSON/YAML schemas and validation (JSON Schema).
- Event-driven architecture, observers, debouncing, batching.
- Semantic versioning, dependency graphs, conflict resolution.
- Atomic file writes, journaling config, rollback strategies.
- Sandboxing models for extensions (WASM, separate process, capability APIs).
- Asset caching, invalidation and memory limits.
- Accessibility: contrast ratios, reduced motion, font scaling.
- Migration of configuration between schema versions.

## Recommended workflow

1. Read the existing theme manifest and token schema before changing it.
2. Add a token or capability only with a consumer and a test.
3. Validate every theme against the schema before applying it.
4. Apply changes atomically: snapshot, apply, verify, roll back on failure.
5. Emit a single coalesced change event; let components repaint once.
6. Test live switching, restart behavior and recovery from a broken theme.
7. Document the API and update the marketplace compatibility metadata.

## Implementation standards

- Never execute theme code in the shell process. Themes are data; extensions
  run sandboxed with explicit permissions.
- The system must always keep a known-good default profile and boot with it if
  the user profile is invalid.
- No component hard-codes a color, font or spacing value that a token covers.
- Every customization is reversible and previewable when disruptive.
- Configuration writes are atomic (temp file + rename + flush).
- Schema changes require a migration path and a version bump.
- Unknown manifest fields are rejected or ignored explicitly, never silently
  misinterpreted.
- Package installation verifies integrity and signature before extraction.
- Cap the size, count and cache lifetime of assets.

## Testing and verification

- Install, apply, switch and uninstall a theme; verify all consumers update.
- Apply an invalid theme: rejected with a clear message, system unchanged.
- Apply a theme that fails halfway: rollback to the previous profile.
- Corrupt the profile on disk: system boots with defaults.
- Repeated theme switching (hundreds of times) without memory growth.
- Marketplace package tampering: signature failure must abort installation.
- Extension sandbox: a malicious widget cannot read files or spawn processes.
- Migration tests from every released schema version.
- Low-resource mode: heavy effects disabled automatically.

## Common engineering mistakes

- Multiple parallel theme systems that disagree.
- Hard-coded colors in components while a token system exists.
- Applying a theme in place without a rollback path.
- Loading every theme and asset at boot.
- Repainting the whole desktop for one token change.
- Trusting a downloaded theme or extension.
- Ignoring accessibility after theming.
- No schema validation, so a typo crashes the settings app.
- Storing user customization only in memory.

## Security and performance considerations

- Themes are untrusted data; extensions are untrusted code. Treat accordingly.
- Permission prompts for capabilities (filesystem, network, microphone).
- Signature verification and a reviewed marketplace or explicit side-loading.
- Lazy loading, asset caching, damage-only repaint, and a budget per theme.
- Ensure a broken theme cannot lock the user out of recovery.

## Integration with other ZenoxOS components

- `desktop-environment-development` - taskbar, menus, notifications, widgets.
- `graphics-display-engineering` - rendering of themed assets.
- `os-security-engineering` - sandboxing and package verification.
- `filesystem-engineering` - profile and theme storage.
- `low-resource-optimization` - memory and boot-time budgets.
- All applications that inherit global design tokens.

## Documentation requirements

- Token reference with semantic names and defaults.
- Theme manifest specification and example theme.
- Extension API and permission model.
- Marketplace policy and signing procedure.
- Migration guide for schema versions.
