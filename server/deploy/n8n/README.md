# n8n Deployment Workflow (Sanitized Template)

This folder holds a sanitized, importable **n8n** workflow template for deploying
`aethervale-server` to a Ubuntu Linux host (see [ADR-0002](../../../docs/ADR-0002-n8n-deployment.md)).

No internal IPs, hostnames, SSH keys, or webhook secrets are stored here.

## Setup in n8n

1. In n8n, create an **SSH Password / Private Key** credential pointing at your Ubuntu Linux
   Aethervale VM (for example, named `Aethervale Ubuntu SSH`).
2. Import [`deploy-aethervale-server.workflow.json`](deploy-aethervale-server.workflow.json).
3. Open the **SSH Deploy & Restart** and **Post-Deploy QA Smoke** nodes and attach your Ubuntu
   SSH credential.
4. Adjust `deploy_dir` or `deploy_mode` (`systemd` or `container`) in the **Deploy Config** node if
   your VM uses a different path.
5. Click **Execute Workflow** (manual trigger) to verify green CI on `main`, roll out the server,
   and run `aethervale-qa --addr 127.0.0.1:7777 --suite smoke --smoke-fixed-accounts`.

## Smoke accounts

For an existing n8n workflow, edit the **Post-Deploy QA Smoke** node and append `--smoke-fixed-accounts` to its `aethervale-qa --suite smoke` command. Updating this repository template does not change workflows already imported into n8n. Make this change when deploying a QA build that supports the flag.

The first run creates three fixed accounts (`QaSmoke_Ping`, `QaSmoke_A`, `QaSmoke_B`) and their characters; later runs reuse them. Accounts cannot currently be deleted through the client protocol. Do not run multiple fixed-account smoke tests against the same server concurrently.

## Smoke password

Before running the workflow, set `AETHERVALE_SMOKE_PASSWORD` as a secret environment variable on the self-hosted n8n instance (for example, in its protected service environment file). Generate a strong password of 8–128 characters and keep the same value for later deploys. Never commit it or paste it into the workflow or Deploy Config node.

The `Post-Deploy QA Smoke` node reads `$env.AETHERVALE_SMOKE_PASSWORD` and base64-encodes it so that quotes and other shell characters are passed safely to the remote process environment. n8n must allow this variable to be read in expressions (`N8N_BLOCK_ENV_ACCESS_IN_NODE`). For an existing workflow, copy the whole command from the template's smoke node. The resolved remote command contains the encoded password, which is reversible, so the template disables saving successful and failed execution data; apply the same setting to existing workflows.

`aethervale-qa --suite smoke --smoke-fixed-accounts` exits with code 2 before connecting if `AETHERVALE_SMOKE_PASSWORD` is unset or empty, and never prints the password.
