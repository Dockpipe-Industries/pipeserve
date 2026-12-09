# PipeServe agent guidance

For dependent pull or merge requests, use `dorkpipe-pr-stacks` ([the curated stack skill](https://github.com/Dockpipe-Industries/dorkpipe/tree/67efed78ef0daf09a79490d6a5128b757d568257/packages/dorkpipe/resolvers/dorkpipe/assets/skills/dorkpipe-pr-stacks)) to verify the chain, number its layers, and show the final landing branch.

## Readable code

Write code for a human reader. Use descriptive names, normal indentation, and one statement per line. Give control-flow bodies their own indented lines and break long expressions or calls where the structure is easier to follow.

Preserve blank lines between logical sections. Do not compress or remove spacing that aids readability.

Separate input validation, setup, the main operation, and result handling when they form distinct blocks. Keep closely related statements together so the spacing shows how the code flows.

Apply this guidance to PipeLang, host code, tests, fixtures, and scripts. Read the changed functions in the final diff and expand dense blocks before handing them over for review.
