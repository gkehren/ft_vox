#!/usr/bin/env python3
"""GPU workflow trust-policy guard (PR #244 review, hardened for #499).

Stdlib-only fail-closed structural checks on .github/workflows/gpu-validation.yml:
  1. Comments are stripped outside quotes before structural evaluation so
     commented-out safety lines can never satisfy a check.
  2. Top-level `on:` trigger mapping allows ONLY `workflow_dispatch` (rejects
     pull_request, pull_request_target, push, schedule, repository_dispatch,
     workflow_call, merge_group, workflow_run, or any other event).
  3. Top-level `permissions:` must be present and contain ONLY `contents: read`.
  4. Job-level `permissions:` overrides are rejected unless strictly equal to
     `contents: read` (or empty `{}`).
  5. Every job targeting `self-hosted` (or `gpu`) must have an `if:` condition
     requiring BOTH `github.event_name == 'workflow_dispatch'` AND
     `github.ref == 'refs/heads/main'` (with no `||` widening).
  6. Every `actions/checkout` step in a self-hosted/gpu job must explicitly set
     `persist-credentials: false` in its `with:` mapping.
  7. No privileged package installation (`sudo`) in any uncommented line.
  8. No `secrets.*` reference in any uncommented line.
  9. cpu-boundary.yml keeps its per-PR `pull_request` trigger.

Usage: python3 tests/check_gpu_workflow.py [--repo-root DIR]
Exit 0 on pass, 1 on any violation.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys


def strip_yaml_comment(line: str) -> str:
    """Remove trailing YAML comments outside single/double quotes."""
    in_single = False
    in_double = False
    i = 0
    while i < len(line):
        ch = line[i]
        if ch == "\\" and in_double:
            i += 2
            continue
        if ch == "'" and not in_double:
            in_single = not in_single
        elif ch == '"' and not in_single:
            in_double = not in_double
        elif ch == "#" and not in_single and not in_double:
            if i == 0 or line[i - 1].isspace():
                return line[:i].rstrip()
        i += 1
    return line.rstrip()


def _indent(line: str) -> int:
    return len(line) - len(line.lstrip(" "))


def _clean_lines(text: str) -> list[str]:
    out: list[str] = []
    for raw in text.splitlines():
        stripped = strip_yaml_comment(raw)
        if stripped.strip():
            out.append(stripped)
    return out


def _extract_top_level_block(lines: list[str], key: str) -> tuple[str | None, list[str]]:
    """Return (inline_value_or_None, child_lines) for a top-level YAML key."""
    pattern = re.compile(rf"^{re.escape(key)}:(.*)$")
    for idx, line in enumerate(lines):
        if _indent(line) != 0:
            continue
        m = pattern.match(line)
        if not m:
            continue
        inline = m.group(1).strip()
        children: list[str] = []
        for nxt in lines[idx + 1 :]:
            if _indent(nxt) == 0:
                break
            children.append(nxt)
        return inline, children
    return None, []


def _top_level_key_exists(lines: list[str], key: str) -> bool:
    pattern = re.compile(rf"^{re.escape(key)}:")
    return any(_indent(line) == 0 and pattern.match(line) for line in lines)


def _child_map_keys(block_lines: list[str]) -> dict[str, tuple[str, list[str]]]:
    """Parse immediate child mapping keys of an indented YAML block."""
    if not block_lines:
        return {}
    base_indent = min(_indent(line) for line in block_lines)
    result: dict[str, tuple[str, list[str]]] = {}
    i = 0
    while i < len(block_lines):
        line = block_lines[i]
        ind = _indent(line)
        if ind != base_indent:
            i += 1
            continue
        m = re.match(r"^\s*([A-Za-z0-9_.-]+):(.*)$", line)
        if not m:
            result[line.strip()] = ("", [])
            i += 1
            continue
        k = m.group(1)
        inline = m.group(2).strip()
        children: list[str] = []
        j = i + 1
        while j < len(block_lines) and _indent(block_lines[j]) > base_indent:
            children.append(block_lines[j])
            j += 1
        result[k] = (inline, children)
        i = j
    return result


def _parse_permissions(inline: str, children: list[str]) -> tuple[bool, str]:
    """Validate a permissions mapping is strictly `contents: read` (or empty)."""
    if inline:
        cleaned = inline.replace(" ", "")
        if cleaned == "{}":
            return True, ""
        if cleaned in ("{contents:read}",):
            return True, ""
        return False, f"unexpected inline permissions '{inline}'"
    if not children:
        return False, "empty permissions block without explicit 'contents: read'"
    perms = _child_map_keys(children)
    if set(perms.keys()) != {"contents"}:
        return False, f"disallowed permission scopes: {sorted(perms.keys())}"
    val, sub = perms["contents"]
    if sub or val.strip() != "read":
        return False, f"contents permission must be 'read', got '{val}'"
    return True, ""


def _parse_checkout_steps(job_children: list[str]) -> list[tuple[bool, list[str]]]:
    """Find actions/checkout steps and return list of (has_persist_false, issues)."""
    # Locate steps: block inside job
    job_keys = _child_map_keys(job_children)
    if "steps" not in job_keys:
        return []
    _, steps_lines = job_keys["steps"]
    if not steps_lines:
        return []

    step_indent = min(_indent(line) for line in steps_lines if line.lstrip().startswith("-"))
    step_blocks: list[list[str]] = []
    cur: list[str] = []
    for line in steps_lines:
        if _indent(line) == step_indent and line.lstrip().startswith("-"):
            if cur:
                step_blocks.append(cur)
            cur = [line]
        else:
            cur.append(line)
    if cur:
        step_blocks.append(cur)

    checkouts: list[tuple[bool, list[str]]] = []
    for block in step_blocks:
        joined = "\n".join(block)
        if not re.search(r"(?:^-\s+|\s+)uses:\s*['\"]?actions/checkout@", joined, re.MULTILINE):
            continue
        has_persist_false = False
        in_with = False
        with_indent = 0
        for line in block:
            normalized = re.sub(r"^(\s*)-\s+", r"\1  ", line)
            ind = _indent(normalized)
            m_with = re.match(r"^\s*with:\s*$", normalized)
            if m_with:
                in_with = True
                with_indent = ind
                continue
            if in_with:
                if ind <= with_indent:
                    in_with = False
                elif re.match(r"^\s*persist-credentials:\s*false\s*$", normalized):
                    has_persist_false = True
        checkouts.append((has_persist_false, []))
    return checkouts


def check_workflows(gpu: str, cpu: str | None) -> list[str]:
    violations: list[str] = []
    gpu_lines = _clean_lines(gpu)
    gpu_clean = "\n".join(gpu_lines)

    # 1+2. Trigger surface: workflow_dispatch ONLY (allowlist, fail-closed).
    if not _top_level_key_exists(gpu_lines, "on"):
        violations.append("gpu-validation.yml must define a top-level 'on:' trigger block")
    else:
        on_inline, on_children = _extract_top_level_block(gpu_lines, "on")
        if on_inline:
            # Allow only `on: workflow_dispatch` or `on: [workflow_dispatch]`.
            norm = on_inline.strip()
            if norm not in ("workflow_dispatch", "[workflow_dispatch]"):
                violations.append(
                    f"gpu-validation.yml trigger must be strictly workflow_dispatch, got '{on_inline}'"
                )
        else:
            triggers = _child_map_keys(on_children)
            if set(triggers.keys()) != {"workflow_dispatch"}:
                violations.append(
                    f"gpu-validation.yml must be workflow_dispatch-only; found triggers {sorted(triggers.keys())}"
                )

    # 3. Minimal top-level permissions: exactly `contents: read`.
    if not _top_level_key_exists(gpu_lines, "permissions"):
        violations.append("gpu-validation.yml must explicitly set top-level permissions: { contents: read }")
    else:
        perm_inline, perm_children = _extract_top_level_block(gpu_lines, "permissions")
        ok, err = _parse_permissions(perm_inline or "", perm_children)
        if not ok:
            violations.append(f"top-level permissions violation: {err}")

    # 4+5+6. Structural job checks.
    if not _top_level_key_exists(gpu_lines, "jobs"):
        violations.append("gpu-validation.yml must define a top-level 'jobs:' block")
    else:
        _, jobs_children = _extract_top_level_block(gpu_lines, "jobs")
        jobs = _child_map_keys(jobs_children)
        gpu_jobs_found = 0
        for job_name, (_, job_lines) in jobs.items():
            job_keys = _child_map_keys(job_lines)
            if "permissions" in job_keys:
                jp_inline, jp_children = job_keys["permissions"]
                ok, err = _parse_permissions(jp_inline, jp_children)
                if not ok:
                    violations.append(f"job '{job_name}' permissions override violation: {err}")

            runs_on_text = ""
            if "runs-on" in job_keys:
                ro_inline, ro_children = job_keys["runs-on"]
                runs_on_text = " ".join([ro_inline] + ro_children)
            is_gpu_job = ("self-hosted" in runs_on_text) or bool(re.search(r"\bgpu\b", runs_on_text))
            if not is_gpu_job:
                continue

            gpu_jobs_found += 1
            if "if" not in job_keys:
                violations.append(
                    f"GPU job '{job_name}' must specify an 'if:' condition pinning workflow_dispatch and refs/heads/main"
                )
            else:
                if_inline, if_children = job_keys["if"]
                cond = " ".join([if_inline] + if_children)
                if "||" in cond:
                    violations.append(f"GPU job '{job_name}' condition must not widen trust with '||': {cond}")
                if "github.event_name == 'workflow_dispatch'" not in cond:
                    violations.append(
                        f"GPU job '{job_name}' condition must require github.event_name == 'workflow_dispatch'"
                    )
                if "github.ref == 'refs/heads/main'" not in cond:
                    violations.append(
                        f"GPU job '{job_name}' condition must pin github.ref == 'refs/heads/main'"
                    )

            checkouts = _parse_checkout_steps(job_lines)
            for idx, (has_persist_false, _) in enumerate(checkouts, 1):
                if not has_persist_false:
                    violations.append(
                        f"GPU job '{job_name}' actions/checkout step #{idx} must set persist-credentials: false"
                    )

        if gpu_jobs_found == 0:
            violations.append("expected at least one self-hosted GPU runner job")

    # 7. No privileged package installation in any uncommented line.
    if re.search(r"\bsudo\b", gpu_clean):
        violations.append("no sudo/privileged package installation in the GPU workflow")

    # 8. No secrets exposure in any uncommented line.
    if re.search(r"\bsecrets\.", gpu_clean):
        violations.append("the GPU workflow must not reference secrets.*")

    # 9. CPU CI keeps its per-PR gate.
    if cpu is None:
        violations.append("cpu-boundary.yml missing (the per-PR CPU gate must remain)")
    else:
        cpu_lines = _clean_lines(cpu)
        cpu_on_inline, cpu_on_children = _extract_top_level_block(cpu_lines, "on")
        has_pr = False
        if cpu_on_inline:
            has_pr = "pull_request" in cpu_on_inline
        else:
            has_pr = "pull_request" in _child_map_keys(cpu_on_children)
        if not has_pr:
            violations.append("cpu-boundary.yml must keep its pull_request trigger")

    return violations


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo-root", default=None)
    args = parser.parse_args()
    root = pathlib.Path(args.repo_root) if args.repo_root else pathlib.Path(__file__).resolve().parent.parent
    wf_dir = root / ".github" / "workflows"
    gpu_path = wf_dir / "gpu-validation.yml"
    cpu_path = wf_dir / "cpu-boundary.yml"

    if not gpu_path.is_file():
        print(f"FAIL: missing {gpu_path}")
        return 1
    gpu = gpu_path.read_text(encoding="utf-8")
    cpu = cpu_path.read_text(encoding="utf-8") if cpu_path.is_file() else None
    violations = check_workflows(gpu, cpu)

    if violations:
        for v in violations:
            print(f"FAIL: {v}")
        return 1
    print(
        "GpuWorkflowTrustGuard: PASS (dispatch-only, event+main-ref trust, "
        "minimal permissions, no credentials/sudo/secrets; CPU gate intact)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
