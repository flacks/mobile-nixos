"""Check the patched DAPM graph for clocked silence without microphone inputs."""

import argparse
import re
from pathlib import Path


def graph(source):
    routes = re.findall(r'\{"([^"]+)",\s*(NULL|"[^"]+"),\s*"([^"]+)"\}', source)
    inputs = set(re.findall(r'SND_SOC_DAPM_INPUT\("([^"]+)"\)', source))
    generators = set(re.findall(r'SND_SOC_DAPM_SIGGEN\("([^"]+)"\)', source))
    return routes, inputs, generators


def dependencies(routes, selected, output):
    seen = set()
    pending = [output]
    while pending:
        node = pending.pop()
        if node in seen:
            continue
        seen.add(node)
        for sink, control, source in routes:
            if sink == node and (
                control == "NULL" or control.strip('"') == selected.get(node)
            ):
                pending.append(source)
    return seen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    routes, inputs, generators = graph(source)
    for dai in range(1, 4):
        for decimator in range(8):
            selected = {
                f"TX_AIF{dai}_CAP Mixer": f"DEC{decimator}",
                f"TX DEC{decimator} MUX": "MSM_DMIC",
                f"TX DMIC MUX{decimator}": "ZERO",
            }
            silent = dependencies(routes, selected, f"TX_AIF{dai} CAP")
            # soc-dapm.c treats SIGGEN as an internal source on every card.
            # INPUT is not a source when the machine declares fully_routed.
            for fully_routed in (False, True):
                sources = generators | (set() if fully_routed else inputs)
                assert silent & sources, "ZERO disconnects the active transmit source"
            assert "TX_MCLK" in silent, "Clocked silence requires the TX clock"
            assert not any(
                re.fullmatch(r"TX (DMIC\d+|SWR_.*)", node) for node in silent
            ), "ZERO must not power a physical microphone"
            selected[f"TX DMIC MUX{decimator}"] = "DMIC1"
            microphone = dependencies(routes, selected, f"TX_AIF{dai} CAP")
            assert "TX DMIC1" in microphone & inputs
            selected[f"TX_AIF{dai}_CAP Mixer"] = None
            disabled = dependencies(routes, selected, f"TX_AIF{dai} CAP")
            assert not disabled & (inputs | generators), (
                "Disabling the mixer must still remove its input"
            )
    print(
        "24 DAPM paths preserve clocked ZERO on both card policies, physical DMIC and disabled mixers"
    )


if __name__ == "__main__":
    main()
