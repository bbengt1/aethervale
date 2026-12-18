# n8n Deployment Workflow (Sanitized Template)

This folder holds a sanitized, importable **n8n** workflow template for deploying
`aethervale-server` to a Rocky Linux 9 host (see [ADR-0002](../../../docs/ADR-0002-n8n-deployment.md)).

No internal IPs, hostnames, SSH keys, or webhook secrets are stored here.

## Setup in n8n

1. In n8n, create an **SSH Password / Private Key** credential pointing at your Rocky Linux 9
   Aethervale VM (for example, named `Aethervale Rocky 9 SSH`).
2. Import [`deploy-aethervale-server.workflow.json`](deploy-aethervale-server.workflow.json).
3. Open the **SSH Deploy & Restart** and **Post-Deploy QA Smoke** nodes and attach your Rocky 9
   SSH credential.
4. Adjust `deploy_dir` or `deploy_mode` (`systemd` or `container`) in the **Deploy Config** node if
   your VM uses a different path.
5. Click **Execute Workflow** (manual trigger) to verify green CI on `main`, roll out the server,
   and run `aethervale-qa --addr 127.0.0.1:7777 --suite smoke`.
