# ADR-0002: Ubuntu Linux Deployment Pipeline via n8n

- **Status:** Accepted (Milestone 1)
- **Date:** 2026-12-18
- **Owner:** Aethervale Architect

## Context

`bbengt1/aethervale` is a public MIT repository targeting a home-lab **Ubuntu Linux** VM for
Milestone 1 (and multi-node Ubuntu Linux hosts in later milestones). Exposing SSH directly to
GitHub Actions runners or embedding home-lab hostnames, LAN IPs, or deploy keys in the public
repository is unacceptable.

Brent runs a self-hosted **n8n** instance on the home-lab network and has directed the team to
route Aethervale server deployments through n8n, starting with a **manual trigger** for Milestone 1.

## Decision

All deployments to Aethervale Linux server nodes are orchestrated by **n8n** using a sanitized,
importable workflow template tracked in `server/deploy/n8n/`.

### Deployment Flow (Milestone 1 — Manual Trigger)

```
  Operator clicks "Execute Workflow" in n8n (manual trigger, default ref: main)
          │
          ▼
  1. GitHub CI Gate (HTTP Request -> GitHub combined status / check-runs API)
     - Resolves HEAD SHA of `main` (or specified ref)
     - Aborts unless every required CI check on that SHA succeeded
          │
          ▼
  2. Ubuntu Linux Deploy (n8n SSH node, using n8n SSH Credential)
     - Updates checkout on the Aethervale VM to the verified SHA
     - Rebuilds & restarts `aethervale-server` (systemd unit or Docker container)
          │
          ▼
  3. Post-Deploy Smoke Gate (n8n SSH node)
     - Runs `aethervale-qa --addr 127.0.0.1:7777 --suite smoke --smoke-fixed-accounts` against the live server
     - Passes `AETHERVALE_SMOKE_PASSWORD` from an n8n host secret environment variable; exits before connecting if it is unset or empty
     - Fails the workflow run loudly if the smoke suite does not pass
```

### Security & Public-Repo Hygiene

- **Zero secrets or LAN details in git:** No internal hostnames, LAN IPs, SSH private keys,
  webhook tokens, or n8n instance URLs may be committed to `bbengt1/aethervale`.
- **Credential storage:** SSH keys and target VM addresses live exclusively in n8n's encrypted
  Credentials store (or local n8n environment variables).
- **Smoke password:** Fixed smoke accounts use `AETHERVALE_SMOKE_PASSWORD`, supplied as an n8n secret
  (a secret environment variable of the self-hosted n8n instance) and never committed or logged.
- **CI gate enforced:** Nothing deploys unless all GitHub CI checks pass on the target commit SHA.

### Scaling Path (Milestone 2+)

- **Automatic deploys:** Swap or add an authenticated n8n Webhook trigger invoked by GitHub Actions
  after green CI on `main` or release tags (`v*`), without changing the deploy or smoke nodes.
- **Multi-node Ubuntu Linux fleet:** Fan out the SSH/container rollout across stateless Gateway
  nodes and sharded Zone nodes (ADR-0001) using an n8n inventory list, running `aethervale-qa`
  against each node before marking the rollout green.

## Consequences

- **Positive:** No inbound SSH exposure to the public internet, auditable deploy history inside n8n,
  and an automated post-deploy `aethervale-qa --suite smoke --smoke-fixed-accounts` verification on every rollout.
- **Trade-off:** Initial one-time import of the sanitized workflow JSON and SSH credential setup in
  n8n once the Ubuntu Linux VM is provisioned.
