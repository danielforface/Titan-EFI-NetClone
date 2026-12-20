#!/usr/bin/env python3
"""Analyze actual NET_CAUSAL_5S samples, never fabricate physical NIC speed.

Pacer capacity is a policy envelope, not an observed wire rate. Durations
inside the pacing loop and TX completions can overlap; never add them to
compute a fake 'percentage of total time'. This tool is read-only.
"""
from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

SAMPLE = re.compile(r"NET_CAUSAL_5S\s+([^\r\n]+)")
PAIR = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=(\d+)")


def diagnose_sample(sample: dict[str, int]) -> dict[str, object]:
    width = sample.get("windowMs", 0)
    wire = sample.get("wireKiBs", 0)
    policy = sample.get("policyKiBs", 0)
    fresh = sample.get("freshPeers", 0)
    cohort = sample.get("cohort", 0)
    burst = sample.get("configuredBurst", 0)
    delay = sample.get("configuredDelayUs", 0)
    required = (
        "windowMs", "wireKiBs", "policyKiBs", "freshPeers", "cohort",
        "configuredBurst", "configuredDelayUs", "paceWallMs",
        "paceStallMs", "paceControlMs", "pacePollMs", "sourceReadMs",
        "ctrlMs", "guiMs", "txCompletionSumMs",
        "txSubmitMs", "txSubmitCalls", "txSubmitPeakUs", "txQueuePollMs", "txQueuePollCalls",
    )
    missing = sorted(set(required) - sample.keys())
    if missing or width <= 0 or cohort <= 0:
        return {"confidence": "INSUFFICIENT", "missing": missing, "observations": []}
    observations: list[str] = []
    if fresh < cohort:
        observations.append("RECEIVER_FEEDBACK_INCOMPLETE")
        if burst <= 4:
            observations.append("COHORT_BURST_FOUR_CLAMP")
        if delay >= 1000:
            observations.append("FEEDBACK_SAFETY_PACING")
    if policy and wire * 10 >= policy * 5 and wire * 10 <= policy * 12:
        observations.append("OBSERVED_RATE_NEAR_PACING_ENVELOPE")
    if sample["paceWallMs"] * 4 > width:
        observations.append("PACING_LOOP_SIGNIFICANT")
    if sample["pacePollMs"] * 4 > width:
        observations.append("PACER_UDP_POLL_COST_SIGNIFICANT")
    if sample["paceControlMs"] * 4 > width:
        observations.append("PACER_CONTROL_COST_SIGNIFICANT")
    if sample["txSubmitMs"] * 4 > width:
        observations.append("FIRMWARE_TRANSMIT_CALL_COST_SIGNIFICANT")
    if sample["txQueuePollMs"] * 4 > width:
        observations.append("FIRMWARE_TX_QUEUE_POLL_COST_SIGNIFICANT")
    if sample["sourceReadMs"] * 4 > width:
        observations.append("SOURCE_READ_COST_SIGNIFICANT")
    if sample["guiMs"] * 4 > width:
        observations.append("GUI_PAINT_COST_SIGNIFICANT")
    if sample.get("cliMs", 0) * 4 > width:
        observations.append("CLI_PAINT_COST_SIGNIFICANT")
    if sample["ctrlMs"] * 4 > width:
        observations.append("CONTROL_SERVICE_COST_SIGNIFICANT")
    if not observations:
        observations.append("BOTTLENECK_NOT_IDENTIFIED_BY_CURRENT_COUNTERS")
    return {
        "confidence": "MEASURED_UEFI_COUNTERS_NOT_PHY_PROOF",
        "observations": observations,
        "wireKiBs": wire,
        "policyKiBs": policy,
        "rateToPolicyPct": round(wire * 100 / policy, 1) if policy else None,
        "receiverReports": fresh,
        "cohort": cohort,
        "guiPaintFractionPct": round(sample["guiMs"] * 100 / width, 1),
        # Legacy firmware did not measure terminal cost. Preserve unknown.
        "cliPaintFractionPct": (
            round(sample["cliMs"] * 100 / width, 1) if "cliMs" in sample else None
        ),
        "pacingWallFractionPct": round(sample["paceWallMs"] * 100 / width, 1),
        "pacingControlFractionPct": round(sample["paceControlMs"] * 100 / width, 1),
        "pacingPollFractionPct": round(sample["pacePollMs"] * 100 / width, 1),
        "firmwareSubmitFractionPct": round(sample["txSubmitMs"] * 100 / width, 1),
        "firmwareQueuePollFractionPct": round(sample["txQueuePollMs"] * 100 / width, 1),
    }


def analyze(text: str) -> dict[str, object]:
    samples = []
    cores = list(SAMPLE.finditer(text))
    for index, match in enumerate(cores):
        values = {key: int(value) for key, value in PAIR.findall(match.group(1))}
        # Firmware prints two short lines because GOP redraw may interleave
        # a large console Print. Associate the NEXT detail with this core,
        # never with a later five-second sample.
        segment_end = cores[index+1].start() if index+1 < len(cores) else len(text)
        details = re.search(r"NET_CAUSAL_DETAIL_5S[^\r\n]*",
                            text[match.end():segment_end])
        if details:
            values.update({k: int(v) for k, v in PAIR.findall(details.group(0))})
        if "delayUs" in values:
            values["configuredDelayUs"] = values["delayUs"]
        if "burst" in values:
            values["configuredBurst"] = values["burst"]
        samples.append({"raw": values, "assessment": diagnose_sample(values)})
    return {
        "sampleCount": len(samples),
        "status": "MEASURED" if samples else "NO_CAUSAL_SAMPLES",
        "samples": samples,
        "uiTotals": [
            {k: int(v) for k, v in PAIR.findall(line)}
            for line in re.findall(r"SERVER_UI_RESULT [^\r\n]*", text)
        ],
        "disclaimer": (
            "No PHY negotiation evidence. Nominal pacer rate is a modeled "
            "upper envelope. Nested phase durations and in-flight TX "
            "completion durations are not additive."
        ),
    }


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("logs", nargs="+", type=Path)
    ap.add_argument("--output", type=Path)
    args = ap.parse_args()
    results = {p.name: analyze(p.read_text(errors="replace")) for p in args.logs}
    encoded = json.dumps(results, indent=2, ensure_ascii=False)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded + "\n", encoding="utf-8")
    print(encoded)


if __name__ == "__main__":
    main()
