---
name: learn
description: "Capture strategic, reusable knowledge discovered during the session and save it into the target project's standing guidance. Use when the user says \"/learn\" or \"save knowledge\"."
allowed-tools: Read, Glob, Grep, Edit, AskUserQuestion
metadata:
  revision: "8fd576cd5e28"
---

# Learn

Capture strategic, reusable project knowledge from the current session and save it into the target repository's standing guidance.

Use repository context, files read or changed during the session, recent validation steps, and project guidance such as `AGENTS.md` to decide what is worth preserving.

## Defaults and requirements
- Capture only strategic knowledge that is likely to help future work in the same project.
- Prefer durable patterns over tactical details from the current task.
- Save each discovery to the file that Step 4 gives for it.
- Corrections from the owner follow `AGENTS.md` section 4, not this skill.
- Treat personal or per-checkout knowledge as opt-in. Only save it when the target project already defines a local destination for that kind of note.
- Avoid duplicating knowledge already present in the target project's guidance files.
- Ask for confirmation before writing anything.

## What qualifies

Include discoveries such as:
- project architecture and structure
- recurring data flow or integration patterns
- project-wide conventions
- configuration approaches that matter across tasks
- testing or verification strategies that future contributors should know
- operational knowledge that saves debugging time later

Exclude details such as:
- the specific bug fixed in this session
- the exact feature implemented here
- temporary workarounds
- one-off code edits with no broader pattern
- stray TODOs or historical notes

## Decision criteria

For each candidate discovery, ask:
- Will this still help someone understand the project in 6 months?
- Is this a project-wide convention or a repeated pattern?
- Would knowing this speed up future debugging or implementation?
- Is this better captured as standing guidance than as task history?

## Workflow

### Step 1: Check project memory guidance

Before classifying discoveries, inspect the target repository's guidance files:

- start with `AGENTS.md` when it exists
- read any other project guidance files or host-exposed instruction files that define where project memory should live

Do not assume a cross-agent global user-memory file. This skill is project-focused unless the target project explicitly says otherwise.

### Step 2: Review existing project memory

Read the current content of the Step 4 destination files before proposing additions.

If the project has already opted into a separate local or per-developer memory destination, read that too so you can avoid duplicates and classify discoveries correctly.

### Step 3: Extract candidate knowledge

Review the current session and identify strategic knowledge worth preserving:

1. note important patterns discovered while reading or changing code
2. filter out tactical work that only matters to this task
3. group remaining findings into concise, reusable guidance

### Step 4: Classify each discovery

Classify each item by what it is about:

- tips for agents (building, testing, debugging, VM, cdb, Codex): `docs/agent-env.md`
- description of the project (architecture, build and test commands, file formats), never tips: `README.md`
- code style: `STYLE.md`
- how agents work: `AGENTS.md`
- private details (machine names, paths, bucket): never in the repo, because it's public

If a discovery is private, local-only or fits none of these files, do not silently write it into shared guidance. Mention that it should be skipped or handled manually.

### Step 5: Prepare proposed additions

Present only genuinely new discoveries and show where each one would be saved.

Example format:

```markdown
## Build and verification -> docs/agent-env.md
- Run `pnpm lint` before `pnpm test` because lint catches generated-file drift first.

## Local environment note -> project-defined local memory
- This checkout needs `FOO_USE_LEGACY_SSL=1` for local integration tests on Windows.
```

### Step 6: Confirm what to save

Keep confirmation granular. Offer:
- everything
- one or more individual discoveries
- none

Use `AskUserQuestion` for the save confirmation step when you have it; otherwise ask in chat and wait for the answer.

Build the choices from the discovered items:
- All: save every discovery to its inferred destination.
- Individual items: include up to 2-3 of the most significant discoveries as separate choices.
- None: skip saving.

When there is only one discovery, ask a simple yes or no question.

If the user selects individual items, save only those items and keep the inferred destinations shown in the proposal.

### Step 7: Write the selected knowledge

Append or merge the approved discoveries into their selected destinations.

Keep the wording concise and reusable. Preserve the existing style and structure of the destination file instead of introducing a new format unless the file already invites one.

## Response structure

```text
## Candidate Knowledge
- [destination] ...

## Recommendation
...what should be saved and why...
```

## Key principles
- Default to project memory, not task history.
- Defer to project-defined routing when it exists.
- Do not invent a local-memory convention that the project has not adopted.
- Keep saved knowledge concise and reusable.
- Ask before writing.
