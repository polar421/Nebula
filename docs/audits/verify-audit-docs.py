#!/usr/bin/env python3
"""Deterministic consistency checks for the Nebula audit documentation set.

Checks counts, required sections/fields, issue/plan cross-references, MCP
catalog/inventory agreement, duplicate tool registrations, and local links.
Read-only: changes no files. Exit code 0 means all checks passed.
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
REPORT = os.path.join(HERE, "full-application-audit.md")
PLAN = os.path.join(HERE, "remediation-plan.md")
INVENTORY = os.path.join(HERE, "mcp-inventory.md")
CATALOG = os.path.join(HERE, "mcp-catalog.json")

errors = []


def check(condition, message):
    if not condition:
        errors.append(message)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


report = read(REPORT)
plan = read(PLAN)
inventory = read(INVENTORY)
catalog = json.loads(read(CATALOG))

# 1. Report structure and placeholders.
sections = re.findall(r"(?m)^## (\d+)\. ", report)
check(sections == [str(i) for i in range(1, 24)],
      f"report numbered sections are not 1..23: {sections}")
for name, text in (("report", report), ("plan", plan), ("inventory", inventory)):
    check(not re.search(r"\b(TODO|TBD|FIXME)\b", text), f"{name} contains a placeholder token")

# 2. Feature verification matrix.
statuses = ["VERIFIED", "PARTIALLY WORKING", "BROKEN", "NOT IMPLEMENTED", "MOCKED", "UNTESTED", "NOT APPLICABLE"]
matrix = re.findall(r"(?m)^\| ([A-Z]{1,3}\d{2}) \| [^|]+ \| ([A-Z ]+?) \|", report)
counts = {s: 0 for s in statuses}
for _, st in matrix:
    check(st in counts, f"unknown matrix status {st!r}")
    if st in counts:
        counts[st] += 1
check(len(matrix) == 181, f"matrix has {len(matrix)} rows, expected 181")
groups = {re.match(r"[A-Z]+", fid).group(0) for fid, _ in matrix}
check(len(groups) == 10, f"matrix has {len(groups)} groups, expected 10: {sorted(groups)}")
summary = re.search(r"\*\*181 features inspected\*\*.*", report)
check(summary is not None, "executive feature count line not found")
if summary:
    for status, n in counts.items():
        token = f"**{n} {status}**"
        check(token in summary.group(0), f"executive summary missing {token!r}")
    check("10 matrix groups" in summary.group(0), "executive summary must say 10 matrix groups")
expected_counts = {"VERIFIED": 97, "PARTIALLY WORKING": 47, "BROKEN": 2,
                   "NOT IMPLEMENTED": 13, "MOCKED": 0, "UNTESTED": 20,
                   "NOT APPLICABLE": 2}
check(counts == expected_counts, f"matrix counts {counts} != expected {expected_counts}")

# 3. Confirmed issues and severity counts.
issue_heads = list(re.finditer(r"(?m)^#{3,4} ([HML]-\d+) — (.+)$", report))
issue_ids = [m.group(1) for m in issue_heads]
check(len(issue_ids) == len(set(issue_ids)), "duplicate issue IDs")
h_ids = [i for i in issue_ids if i.startswith("H-")]
m_ids = [i for i in issue_ids if i.startswith("M-")]
l_ids = [i for i in issue_ids if i.startswith("L-")]
check(h_ids == ["H-01", "H-02", "H-03"], f"unexpected H issues: {h_ids}")
check(m_ids == [f"M-{i:02d}" for i in range(1, 10)], f"unexpected M issues: {m_ids}")
check(l_ids == [f"L-{i:02d}" for i in range(1, 9)], f"unexpected L issues: {l_ids}")
check(len(re.findall(r"(?m)^- \*\*Severity:\*\*", report)) == 20,
      "expected 20 confirmed issue Severity fields")
for k, (sev, n, ids) in enumerate((("High", 3, h_ids), ("Medium", 9, m_ids), ("Low", 8, l_ids))):
    row = f"| {sev} | {n} ("
    check(row in report, f"issue summary row for {sev} missing")
check("| **Total confirmed** | **20** |" in report, "total confirmed count not 20")
required_fields = ["Severity", "Description", "Evidence", "Affected files",
                   "Reproduction", "Expected", "Actual", "Recommended fix"]
for idx, head in enumerate(issue_heads):
    end = issue_heads[idx + 1].start() if idx + 1 < len(issue_heads) else len(report)
    body = report[head.end():end]
    for field in required_fields:
        check(f"**{field}" in body, f"{head.group(1)} missing field {field!r}")
    if head.group(1)[0] == "H":
        check("**Severity:** High" in body, f"{head.group(1)} severity is not High")
    if head.group(1)[0] == "M":
        check("**Severity:** Medium" in body, f"{head.group(1)} severity is not Medium")
    if head.group(1)[0] == "L":
        check("**Severity:** Low" in body, f"{head.group(1)} severity is not Low")

# 4. Remediation plan tasks and references.
plan_heads = list(re.finditer(r"(?m)^### (P[1-5]-\d{2}) — (.+)$", plan))
plan_ids = [m.group(1) for m in plan_heads]
check(len(plan_ids) == len(set(plan_ids)), "duplicate remediation task IDs")
check(len(plan_ids) == 24, f"expected 24 remediation tasks, got {len(plan_ids)}")
for idx, head in enumerate(plan_heads):
    end = plan_heads[idx + 1].start() if idx + 1 < len(plan_heads) else len(plan)
    body = plan[head.end():end]
    for field in ("Priority", "Description", "Affected components", "Dependencies",
                  "Suggested implementation", "Testing requirements"):
        check(f"**{field}:**" in body, f"{head.group(1)} missing {field!r}")
refs = set(re.findall(r"\bP[1-5]-\d{2}\b", "\n".join((report, plan, inventory))))
for ref in sorted(refs):
    check(ref in plan_ids, f"referenced task {ref} not defined in remediation plan")
check("P5-05" in report, "P5-05 is not referenced in the audit report")
check("P5-06" not in "\n".join((report, plan, inventory)), "stale P5-06 reference present")
check("P2-03" in plan and "M-09" in plan, "M-09 not linked to remediation task P2-03")

# 5. MCP catalog and inventory agreement.
cat_tools = catalog["tools/list"]["tools"]
cat_names = [t["name"] for t in cat_tools]
dupes = sorted({n for n in cat_names if cat_names.count(n) > 1})
check(len(cat_tools) == 202, f"catalog has {len(cat_tools)} tools, expected 202")
check(len(set(cat_names)) == 202, f"catalog has {len(set(cat_names))} unique tool names, expected 202")
check(not dupes, f"unexpected duplicate tool names: {dupes}")
check(catalog.get("status", {}).get("permissions") == "controlled",
      "catalog status permissions is not controlled")
check(sum(1 for t in cat_tools if t.get("annotations", {}).get("readOnlyHint")) == 105,
      "catalog readOnlyHint true count is not 105")
output_schemas = [t["name"] for t in cat_tools if "outputSchema" in t]
check(len(output_schemas) == 24, f"catalog outputSchema count {len(output_schemas)} != 24")
for name in ("get_app_status", "get_recording_settings", "get_audio_status", "get_mcp_status"):
    check(name in output_schemas, f"{name} missing outputSchema in catalog")
check(len(catalog["resources/list"]["resources"]) == 56,
      f"catalog resources != 56: {len(catalog['resources/list']['resources'])}")
check(len(catalog["prompts/list"]["prompts"]) == 5,
      f"catalog prompts != 5: {len(catalog['prompts/list']['prompts'])}")

inv_lines = inventory.splitlines()
tool_rows = []
for line in inv_lines:
    if re.match(r"^\| \d+ \| `", line):
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) == 11:
            tool_rows.append(cells)
check(len(tool_rows) == 202, f"inventory has {len(tool_rows)} tool rows, expected 202")
inv_names = [c[1].strip("`") for c in tool_rows]
check(len(set(inv_names)) == 202, f"inventory has {len(set(inv_names))} unique tool names")
check(len(set(inv_names)) == len(inv_names), "inventory lists duplicate tool rows")
check(sorted(inv_names) == sorted(cat_names), "inventory tool names differ from catalog")
for name in ("set_stream_audio_source", "set_stream_audio_volume", "set_stream_audio_exclusions"):
    rows = [c for c in tool_rows if c[1].strip("`") == name]
    check(len(rows) == 1, f"inventory should list {name} once")
    check(re.search(r"reg:\d+", rows[0][5]) is not None, f"{name} missing registration line")
check(all("Validation evidence (handler)" in l and "Internal functions called (handler)" in l for l in inv_lines if l.startswith("| # | Tool |")),
      "inventory tool header missing new columns")
# Spot-check previously mis-extracted branches.
by_name = {}
for c in tool_rows:
    by_name.setdefault(c[1].strip("`"), []).append(c)
def row(name):
    return by_name[name][0]
check(row("get_component_status")[5].startswith("handler:"), "get_component_status wrong handler")
check("reset" not in row("get_component_status")[6] and "section" not in row("get_component_status")[6],
      "get_component_status output contaminated")
check(row("get_mcp_status")[9] == "—", "get_mcp_status should have no handler error code")
check("updated" not in row("remove_source")[6], "remove_source output contaminated")
for n in ("reset_global_shortcut", "get_overlay_monitor", "list_displays", "refresh_displays"):
    check(row(n)[5].split(";")[0].startswith("handler:"), f"{n} missing overlay handler line")
    check("overlay_unavailable" in row(n)[9], f"{n} missing overlay_unavailable")
check("applied" in row("set_stream_bitrate")[6] and "warnings" in row("set_stream_bitrate")[6],
      "streamVideoResult helper keys missing from set_stream_bitrate output")
# Resource and prompt table rows.
res_rows = [l for l in inv_lines if re.match(r"^\| \d+ \| `[a-z]+://", l)]
check(len(res_rows) == 56, f"inventory resource rows {len(res_rows)} != 56")
for uri in ("mcp://status", "mcp://clients", "mcp://actions"):
    matches = [l for l in res_rows if f"`{uri}`" in l]
    check(matches and "audit direct read" in matches[0], f"{uri} missing direct audit-read note")
    check(uri in report, f"{uri} not mentioned in report")
prompt_section = inventory.split("## Prompts (5)", 1)[-1]
prompt_rows = [l for l in prompt_section.splitlines() if re.match(r"^\| `[a-z_]+` \|", l)]
check(len(prompt_rows) == 5, f"inventory prompt rows {len(prompt_rows)} != 5")
# Coverage counts in inventory.
listed = [c for c in tool_rows if c[10].strip() == "mcp(listed)"]
none_ref = [c for c in tool_rows if c[10].strip() == "none found"]
other_ref = [c for c in tool_rows if c not in listed and c not in none_ref]
check((len(other_ref), len(listed), len(none_ref)) == (191, 10, 1),
      f"inventory coverage counts {(len(other_ref), len(listed), len(none_ref))} != (191, 10, 1)")

# 6. Report metadata claims that the auditor flagged.
check("across 10 matrix groups" in report, "matrix group count wording missing")
check("32 QML files" in report, "QML file count wording missing")
check("619 `check(...)` call sites" in report, "Python check count wording missing")
check("3,268 lines" in report, "documentation line count wording missing")
check("M-09" in report and "Three MCP tools are registered twice" in report,
      "duplicate tool registration issue missing")
check("17.3 UI page-by-page and settings-section audit" in report, "UI audit subsection missing")
check("visual inspection is prohibited" not in report and "prohibited by audit rules" not in report,
      "incorrect visual-inspection prohibition wording present")
check("phase7_sustained` (localhost benchmark)" not in report,
      "simultaneous benchmark misattributed to phase7_sustained")
check("1.565 s" in report and "334,775 FLV bytes" in report,
      "fresh simultaneous benchmark measurements missing")
check("tests/phase7_integration.py:509-524" in report,
      "simultaneous benchmark source test not cited")

# 7. Local links in the audit docs resolve.
for name, text in (("report", report), ("plan", plan), ("inventory", inventory)):
    for target in re.findall(r"\[[^\]]+\]\(([^)#]+)\)", text):
        if "://" in target:
            continue
        candidate = os.path.normpath(os.path.join(HERE, target))
        # References to project files are rooted at the workspace, others relative to docs/audits.
        if not os.path.exists(candidate):
            candidate = os.path.normpath(os.path.join(ROOT, target))
        check(os.path.exists(candidate), f"{name} broken link: {target}")

if errors:
    print(f"FAIL: {len(errors)} problem(s)")
    for e in errors:
        print(" -", e)
    sys.exit(1)
print("PASS: 23 sections; 181 matrix rows (10 groups; 97/47/2/13/0/20/2); "
      "20 confirmed issues (3 High, 9 Medium, 8 Low); 24 plan tasks; "
      "202 unique tools / 24 output schemas; "
      "56 resources; 5 prompts; links and cross-references resolve.")
