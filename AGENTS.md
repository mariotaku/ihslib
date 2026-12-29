# ihslib: instructions for coding agents

ihslib is a C library for streaming from Steam over Steam Remote Play. These rules apply to every coding agent. Read [CLAUDE.md](CLAUDE.md) as well: despite its name, its notes on building and testing, project conventions, the backlog and reverse engineering apply to every agent too.

## Every fix

1. **Make the fix.**
2. **Test it with a real machine:** a real Steam host streaming to a real client device. Reproduce the problem without the fix first, and note what it looked like: packet counts, sizes, timing.
3. **Write an isolated unit test** that sets up the same condition without a real machine. It has to fail without the fix and pass with it.

All three belong to a finished fix. If no real machine is at hand, say in the pull request that step 2 is still open.
