# 08 - Sandbox (use a stronger model if possible)
`SandboxExecutor` implements `Executor` using Podman (rootless) or Docker.
One container per active ticket, named `lazy-<project>-<key>`.

Flags: `--user` non-root, `--memory 2g --cpus 2 --pids-limit 256`, `--cap-drop ALL`,
`--security-opt no-new-privileges`, `--network none` (unless env.yaml says `network: true`).
Mount ONLY the ticket worktree at `/work`. A worktree's `.git` points to the host repo, so
git commands stay on the host; never mount the repo's `.git`.
Never mount the home folder or the container socket. Never pass host environment variables.
Host git on the worktree must run with `-c core.hooksPath=/dev/null`.

Commands run with `exec`, with timeout and output limit. Remove the container when the ticket ends.
On teamd start, remove leftover `lazy-*` containers.
If no container tool is installed, refuse to run and tell the user. Do NOT fall back to the host.

**Test:** inside the sandbox: cannot read `$HOME` of the host, cannot reach the network, can write `/work`.
