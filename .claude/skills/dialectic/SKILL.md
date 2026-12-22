---
name: dialectic
description: "Only when the user explicitly requests dialectic, a stress test of a claim, or the strongest cases for and against a statement. Evaluate opposing arguments independently and verify the conclusion. Ordinary fact-checking, skepticism, code review, or troubleshooting alone do not qualify."
allowed-tools: Read, Glob, Grep, Bash, Agent, AskUserQuestion
metadata:
  revision: "6a10c316308c"
---

# Dialectic

Stress test a statement by developing the strongest supporting case and the strongest opposing case before forming a conclusion.

Use repository context, nearby code, tests, documentation, and project instructions to ground each side in evidence rather than intuition.

## Defaults and requirements
- Define the statement being evaluated before starting the analysis.
- Build two distinct lines of reasoning: a thesis that argues the statement is true and an antithesis that argues the statement is false or incomplete.
- The two analyses only gather evidence; the main agent verifies and concludes.
- Read-only: don't edit files, commit or push. Only the main agent builds or runs tests; two builds in one worktree can clash.
- Prefer separate fresh-context analysis runs for the thesis and antithesis so neither side inherits the other's reasoning or consumes its context window.
- If the host supports parallel subagents or equivalent isolated analysis runs, use them.
- Do not preload the antithesis with thesis findings. Each side should inspect the code or documents independently.
- If no isolation mechanism exists, a same-thread sequential pass is a degraded fallback because the antithesis inherits prior context and has less remaining context window. If that fallback is unavoidable, state the limitation and explicitly search for contradictory evidence.
- Require both sides to cite concrete evidence such as file paths, line numbers, tests, commands, measurements, or documented requirements.
- After synthesis, verify the conclusion against the cited implementation or documentation before presenting it as final.
- If key evidence is missing, say so directly instead of filling the gap with speculation.

## When to use

Require an explicit request for this method. "Is this really true?" and "Is the implementation thread-safe?" call for direct verification, not two investigations. Don't launch opposing analyses just because a question is difficult or high stakes.

## Workflow

### Step 1: Define the statement

Restate the claim, design choice, bug theory, or review question in one clear sentence so both sides are analyzing the same thing.

### Step 2: Launch isolated analyses

Launch the thesis and antithesis as two separate subagents with fresh context.

Launch both in the same assistant message so they run in parallel instead of sequentially.

Give both the same statement and evidence requirements, tell both they are read-only and must not build or run tests, and do not pass thesis findings into the antithesis prompt.

### Step 3: Build the thesis

Find the strongest evidence that the statement is true.

- what works well
- supporting facts and implementation details
- benefits, improvements, and successful outcomes
- constraints or assumptions that make the statement hold

### Step 4: Build the antithesis

Find the strongest evidence that the statement is false, incomplete, or riskier than it first appears.

- problems, risks, and anti-patterns
- edge cases and failure modes
- hidden costs or tradeoffs
- assumptions that break under different conditions

### Step 5: Synthesize

Compare the two sides and produce an objective conclusion.

- weigh the evidence instead of counting arguments
- identify where both sides agree, because that is usually the strongest signal
- call out unresolved tensions or missing information
- say whether the statement is supported, contradicted, or only conditionally true

### Step 6: Verify

Before finalizing the answer, verify the synthesis against the cited implementation or documentation.

- read the specific files and line numbers referenced by both sides
- confirm the cited evidence actually exists
- check that the implementation flow matches the claims being made
- correct any misinterpretation or missing context before presenting the conclusion

## Invocation expectations
The user will typically ask:
- Dialectic: this microservice split improves maintainability
- Argue both sides of whether the connection pool fixes the timeout issue
- Stress test this claim: caching reduced database load by 80%
- Prove and disprove whether extracting this interface simplifies testing
- Make the strongest case for and against the claim that this implementation is thread-safe
- Review the changes in `index.html` dialectically

## Output expectations
- Verdict first, then up to 3 evidence points per side, thesis and antithesis separate.
- Cite evidence with specific file paths and line numbers when analyzing code.
- If verification changes the conclusion, say what changed and why.

## Key principles
- Eliminate confirmation bias by deliberately building the best case on both sides.
- Stay evidence-based; avoid general claims without local support.
- Verify the synthesis against the real implementation before treating it as final.
- The goal is a more accurate conclusion, not a rhetorical win for either side.
