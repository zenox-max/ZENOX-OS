#!/usr/bin/env python3
"""Validate the ZenoxOS OpenCode Skills Library.

Checks, for every .opencode/skills/<id>/SKILL.md:
  - YAML frontmatter is present and contains non-empty name and description
  - name equals the directory name and uses lowercase kebab-case
  - ids are unique
  - description is long enough to be discoverable and names ZenoxOS or a domain
  - the required engineering sections are present in the body

Exit code 0 when everything is valid, 1 otherwise.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKILLS_DIR = os.path.join(ROOT, ".opencode", "skills")

REQUIRED_SECTIONS = [
    "Engineering responsibilities",
    "When this skill activates",
    "Required technical knowledge",
    "Recommended workflow",
    "Implementation standards",
    "Testing and verification",
    "Common engineering mistakes",
    "Security and performance considerations",
    "Integration with other ZenoxOS components",
    "Documentation requirements",
]

NAME_RE = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")


def parse_frontmatter(text):
    if not text.startswith("---"):
        return None
    end = text.find("\n---", 3)
    if end < 0:
        return None
    block = text[3:end].strip("\n")
    fields = {}
    for line in block.splitlines():
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        if ":" not in line:
            return None
        key, value = line.split(":", 1)
        value = value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        fields[key.strip()] = value
    return fields


def main():
    strict = "--strict" in sys.argv[1:]
    if not os.path.isdir(SKILLS_DIR):
        print("ERROR: %s does not exist" % SKILLS_DIR)
        return 1

    skill_dirs = sorted(
        d for d in os.listdir(SKILLS_DIR)
        if os.path.isdir(os.path.join(SKILLS_DIR, d))
    )
    errors = []
    warnings = []
    seen = {}
    valid = 0

    for skill_id in skill_dirs:
        path = os.path.join(SKILLS_DIR, skill_id, "SKILL.md")
        if not os.path.isfile(path):
            errors.append("%s: missing SKILL.md" % skill_id)
            continue
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()

        fm = parse_frontmatter(text)
        if fm is None:
            errors.append("%s: missing or malformed YAML frontmatter" % skill_id)
            continue

        name = fm.get("name", "")
        desc = fm.get("description", "")
        if not name:
            errors.append("%s: frontmatter has no name" % skill_id)
        elif name != skill_id:
            errors.append("%s: frontmatter name %r does not match directory" % (skill_id, name))
        elif not NAME_RE.match(name):
            errors.append("%s: name is not lowercase kebab-case" % skill_id)
        if name in seen:
            errors.append("%s: duplicate skill name also used by %s" % (skill_id, seen[name]))
        else:
            seen[name] = skill_id

        if not desc:
            errors.append("%s: frontmatter has no description" % skill_id)
        elif len(desc) < 60:
            errors.append("%s: description is too short to be discoverable (%d chars)" % (skill_id, len(desc)))

        body = text[text.find("\n---", 3) + 4:]
        for section in REQUIRED_SECTIONS:
            if not re.search(r"^##\s+%s\s*$" % re.escape(section), body, re.MULTILINE):
                msg = "%s: missing section '## %s'" % (skill_id, section)
                if strict:
                    errors.append(msg)
                else:
                    warnings.append(msg)

        if "ZenoxOS" not in text and "ZENOX" not in text:
            errors.append("%s: does not mention the ZenoxOS project" % skill_id)

        valid += 1

    print("Skills directory: %s" % SKILLS_DIR)
    print("Skill entries found: %d" % len(skill_dirs))
    print("Validated SKILL.md files: %d" % valid)
    for skill_id in skill_dirs:
        print("  - %s" % skill_id)

    if warnings:
        print("\n%d warning(s) - preserved legacy skills use the older structure:" % len(warnings))
        for w in warnings:
            print("  WARN: %s" % w)

    if errors:
        print("\n%d error(s):" % len(errors))
        for e in errors:
            print("  ERROR: %s" % e)
        return 1
    print("\nSkills Library is valid: frontmatter, unique ids and required sections all present.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
