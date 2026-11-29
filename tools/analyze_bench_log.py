#!/usr/bin/env python3
"""Extrai métricas da Serial, sem reproduzir linhas do log nem certificar a bancada."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re


MEMORY = ("interno_livre", "interno_min", "bloco_max", "psram_init", "psram_total",
          "psram_livre", "stack_loop", "stack_tela", "stack_saidas")
COUNTERS = ("reconexoes_lora", "uplinks_uart", "rx_ok", "rx_rejeitados",
            "uart_invalidas", "tela_refresh", "tela_falhas")
BOOT = "IoT Pager - servidor de configuracoes"
VALUES = re.compile(r"(?<!\w)([a-z0-9_]+)=(\d+)(?!\w)")
MODE = re.compile(r"Modo: (WIFI_CONFIG|WIFI_CONNECTED|LORA_OPERATION|ERROR)")
RESET = re.compile(r"\breset=(.+?)(?= [a-z_0-9]+=|$)")
NOISE = re.compile(r"\[LoRa\] sem resposta|\[LoRa\] modem nao respondeu|\[ERRO\]")
CALL = re.compile(r"\[RX\].*estado=SUA VEZ!")


def analyze(lines, min_heap=64 * 1024, min_stack=1024, min_block=None):
    samples = defaultdict(list)
    per_boot = defaultdict(dict)
    grouped = defaultdict(lambda: defaultdict(list))
    reset_causes = Counter()
    events = Counter()
    boot = 0
    mode = "desconhecido"
    seen_reset = set()
    for line in lines:
        if BOOT in line:
            boot += 1
            mode = "desconhecido"
        change = MODE.search(line)
        if change:
            mode = change[1]
        if NOISE.search(line):
            events["falhas_comunicacao"] += 1
        if CALL.search(line):
            events["snapshots_de_chamada"] += 1
        cause = RESET.search(line)
        if cause and boot not in seen_reset:
            reset_causes[cause[1].strip()] += 1
            seen_reset.add(boot)
        record = dict(VALUES.findall(line))
        for key in MEMORY:
            if key in record:
                val = int(record[key])
                samples[key].append(val)
                if key in {"interno_livre", "bloco_max"}:
                    grouped[boot, mode][key].append(val)
        for key in COUNTERS:
            if key in record:
                per_boot[key][boot] = max(int(record[key]), per_boot[key].get(boot, 0))

    goals = {"interno_livre": min_heap, "interno_min": min_heap,
             "stack_loop": min_stack, "stack_tela": min_stack, "stack_saidas": min_stack}
    if min_block is not None:
        goals["bloco_max"] = min_block
    metrics = {}
    violations = []
    missing = []
    for name in MEMORY:
        values = samples[name]
        goal = goals.get(name)
        status = "MÉTRICA NÃO COLETADA" if not values else "EVIDÊNCIA INSUFICIENTE"
        if not values:
            missing.append(name)
        elif goal is not None:
            status = "APROVADO" if min(values) >= goal else "REPROVADO"
            if status == "REPROVADO":
                violations.append(name)
        metrics[name] = {"amostras": len(values), "menor": min(values) if values else None,
                         "maior": max(values) if values else None, "meta_minima": goal,
                         "resultado": status}
    counters = {key: sum(per_boot[key].values()) if per_boot[key] else None for key in COUNTERS}
    missing += [key for key, value in counters.items() if value is None]
    if not reset_causes:
        missing.append("causa_reset")
    if any(re.search(r"brownout|watchdog|panic", reason, re.I) for reason in reset_causes):
        violations.append("reset inesperado")
    trends = []
    for (sequence, state), metrics_by_mode in sorted(grouped.items()):
        for name, values in metrics_by_mode.items():
            if len(values) >= 6 and min(values[:3]) - max(values[-3:]) >= 4096:
                trends.append({"boot": sequence, "modo": state, "metrica": name,
                               "queda_minima_bytes": min(values[:3]) - max(values[-3:])})
    return {"resultado": "REPROVADO" if violations else "EVIDÊNCIA INSUFICIENTE",
            "metricas": metrics, "contadores_maximos_somados_por_boot": counters,
            "eventos_observados": dict(events), "boots_observados": boot,
            "causas_reset_reportadas": dict(reset_causes), "violacoes": violations,
            "possiveis_tendencias": trends, "metricas_ausentes": missing}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--min-heap", type=int, default=65536)
    parser.add_argument("--min-stack", type=int, default=1024)
    parser.add_argument("--min-block", type=int, help="meta do maior bloco contíguo, em bytes")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    if min(args.min_heap, args.min_stack, args.min_block or 1) <= 0 or args.min_block == 0:
        parser.error("Metas devem ser positivas.")
    with args.log.open(encoding="utf-8", errors="replace") as stream:
        report = analyze(stream, args.min_heap, args.min_stack, args.min_block)
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(f"Ensaio: {report['resultado']}")
        for key, metric in report["metricas"].items():
            print(f"{key:<16} {metric['resultado']:<25} mínimo {metric['menor']}  amostras {metric['amostras']}")
        for label in ("causas_reset_reportadas", "contadores_maximos_somados_por_boot", "eventos_observados",
                      "violacoes", "possiveis_tendencias", "metricas_ausentes"):
            print(f"{label}: {report[label]}")
        print("Aprovação de uma métrica se refere às amostras disponíveis. O roteiro físico valida a duração e a cobertura.")
    return int(bool(report["violacoes"]))


if __name__ == "__main__":
    raise SystemExit(main())
