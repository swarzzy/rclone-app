---
name: wrong
description: "Reset the agent's approach when the user explicitly asks to rethink it, or evidence shows the agent is pursuing the wrong goal, ignoring a constraint, or repeating a failed strategy without a new hypothesis. Not for wrong data or branches, application failures, routine corrections, retries, or resuming interrupted work."
allowed-tools: Read, Grep, Glob, AskUserQuestion
metadata:
  revision: "ba0be9cb92a3"
---

# Wrong

For the agent doing the work: in a Codex thread that is Codex, not the relaying Claude.

If the owner corrected you, follow `AGENTS.md` section 4 first.

## Decide what needs resetting

The subject is the agent's strategy, not the word "wrong". Reset when the user rejects the approach or the evidence shows continuing it would repeat a mistake.

- "Stop adding retries. We need to prevent duplicate submissions." Revisit the goal and the failed assumption.
- "I was on the wrong branch." Switch context as requested; don't redesign the solution.
- "Try again after the timeout" or "continue where you stopped." Retry or resume if appropriate. A transient failure isn't evidence against the strategy.
- For a newly reported product failure, investigate the system rather than assuming the agent's approach failed.

## Reassess

1. State the intended outcome and the specific assumption or constraint the current approach violated. Check the original request and relevant evidence before suggesting a replacement.
2. Preserve valid work and discard the invalid assumption. A reset is not permission to revert files or erase user changes.
3. Identify the smallest change in direction that addresses the problem. If the approach needs lots of edge-case logic, replace it. If the user already supplied the correction, follow it. Compare alternatives only if a real tradeoff remains; ask only for information that changes the decision.
4. Resume the requested work when authorized, or stop at the recommendation if the user asked for advice. Explain how to verify the new approach. Don't repeat a failed attempt without new evidence.
