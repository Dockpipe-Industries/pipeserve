# PipeServe agent guidance

## Readable code

Write code for a human reader. Use descriptive names, normal indentation, and one statement per line. Give control-flow bodies their own indented lines and break long expressions or calls where the structure is easier to follow.

Preserve blank lines between logical sections. Do not compress or remove spacing that aids readability.

Separate input validation, setup, the main operation, and result handling when they form distinct blocks. Keep closely related statements together so the spacing shows how the code flows.

Apply this guidance to PipeLang, host code, tests, fixtures, and scripts. Read the changed functions in the final diff and expand dense blocks before handing them over for review.

In PipeLang, attach checked `///` XML documentation immediately above the declaration.

## Structured data

Use typed request, response, and configuration models for stable schemas. In PipeLang, use `json(...) Record` and generated codecs. Use the SDK JSON reader and writer for dynamic fields and keep `JsonNode` values within the lifetime of their reader document. Build JSON with these APIs instead of joining or escaping strings by hand.

Compare decoded fields or values in tests. Preserve raw bytes when a test deliberately checks malformed input, exact wire bytes, or incremental framing and document what those bytes prove.

## Pull request stacks

For dependent pull or merge requests, use `dorkpipe-pr-stacks` ([the curated stack skill](https://github.com/Dockpipe-Industries/dorkpipe/tree/67efed78ef0daf09a79490d6a5128b757d568257/packages/dorkpipe/resolvers/dorkpipe/assets/skills/dorkpipe-pr-stacks)) to verify the chain, number its layers, and show the final landing branch.

## Parameter wrapping and method documentation

- When a method or function declaration wraps, keep the first parameter on the
  declaration line. Put each remaining parameter on its own line, indented one
  level from the declaration. Follow language syntax and any required formatter.
- Use language-native documentation comments for public methods and functions,
  such as `///` XML comments in C#. Document private helpers the same way when
  callers need to know about a deadline, a side effect, or a failure condition.
  Describe the contract and meaningful parameters, results, cancellation, and
  failure behavior where they affect callers.

## External Code Reviews

- Always create pull requests in draft mode.
- Never mark a pull request as ready for review.
- Never trigger CodeRabbit reviews or re-reviews.
- Address existing CodeRabbit findings when instructed.
- Only a human may authorize an external review.
