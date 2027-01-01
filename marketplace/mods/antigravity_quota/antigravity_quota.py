import json
import os
import re
import time
from datetime import datetime, timezone
from pathlib import Path

import aui
from aui import ui

SERVICE_NAME = "antigravity-quota"
MOD_NAME = "antigravity_quota"

# ── Configurações registradas na janela Settings (Ctrl+,) ──────────────────
_DEFAULTS = {
    "show_details": False,
    "compact_mode": False,
    "check_interval": 1.0,
    "service_interval": 60,
}

if hasattr(aui, "setting"):
    _DEFAULTS["show_details"] = bool(aui.setting("show_details", "Mostrar detalhes e descrições", False, kind="bool"))
    _DEFAULTS["compact_mode"] = bool(aui.setting("compact_mode", "Modo compacto", False, kind="bool"))
    _DEFAULTS["check_interval"] = float(aui.setting("check_interval", "Frequência de leitura do cache (s)", 1.0, kind="number"))
    _DEFAULTS["service_interval"] = int(aui.setting("service_interval", "Intervalo de polling do serviço (s)", 60, kind="number"))


def _cfg(key):
    fallback = _DEFAULTS.get(key)
    if hasattr(aui, "get_setting"):
        try:
            aui.state["__mod_name__"] = MOD_NAME
            val = aui.get_setting(key, fallback)
            return fallback if val is None else val
        except Exception:
            return fallback
    return fallback

_MOD_FILE = globals().get("__file__")
if _MOD_FILE:
    DATA_PATH = Path(_MOD_FILE).resolve().parent.parent / "antigravity_quota.json"
else:
    DATA_PATH = Path("/home/kleberson/Projeto/a-ui/zig-out/bin/workspace/antigravity_quota.json")

WINDOW_LABELS = {
    "5h": "Janela 5h",
    "weekly": "Semanal",
}

WINDOW_ORDER = {
    "5h": 0,
    "weekly": 1,
}

GROUP_NAME_MAP = {
    "gemini models": "Modelos Gemini",
    "claude and gpt models": "Modelos Claude e GPT",
    "claude models": "Modelos Claude",
    "gpt models": "Modelos GPT",
    "other models": "Outros modelos",
}

BUCKET_NAME_MAP = {
    "weekly limit remaining": "Limite semanal restante",
    "five hour limit remaining": "Limite de 5h restante",
    "5-hour limit remaining": "Limite de 5h restante",
}

LIMIT_LABELS = {
    "5-hour limit": "limite de 5 horas",
    "five-hour limit": "limite de 5 horas",
    "five hour limit": "limite de 5 horas",
    "weekly limit": "limite semanal",
    "daily limit": "limite diário",
    "monthly limit": "limite mensal",
}

QTY_LABELS = {
    "some": "parte do seu",
    "most": "a maior parte do seu",
    "almost all": "quase todo o seu",
    "all": "todo o seu",
}

_LIMIT_PATTERN = r"(5-hour limit|five-hour limit|five hour limit|weekly limit|daily limit|monthly limit)"


def _translate_limit(raw: str) -> str:
    return LIMIT_LABELS.get(raw.strip().lower(), raw)


def _translate_duration(raw: str) -> str:
    text = raw.strip()
    low = text.lower()
    if low in ("less than a minute", "less than 1 minute"):
        return "menos de 1 minuto"
    if low in ("less than an hour", "less than 1 hour"):
        return "menos de 1 hora"
    if low == "a few seconds":
        return "alguns segundos"
    if low == "a moment":
        return "instantes"

    def _unit_repl(match: re.Match) -> str:
        n = int(match.group(1))
        unit = match.group(2).lower()
        if unit.startswith("day"):
            return f"{n} dia" if n == 1 else f"{n} dias"
        if unit.startswith("hour"):
            return f"{n} hora" if n == 1 else f"{n} horas"
        if unit.startswith("min"):
            return f"{n} minuto" if n == 1 else f"{n} minutos"
        if unit.startswith("sec"):
            return f"{n} segundo" if n == 1 else f"{n} segundos"
        return match.group(0)

    text = re.sub(
        r"\b(\d+)\s+(days?|hours?|minutes?|seconds?)\b",
        _unit_repl,
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(r",?\s+and\s+", ", ", text, flags=re.IGNORECASE)
    parts = [p.strip() for p in text.split(",") if p.strip()]
    if len(parts) == 2:
        return f"{parts[0]} e {parts[1]}"
    if len(parts) > 2:
        return ", ".join(parts[:-1]) + f" e {parts[-1]}"
    return text


def _translate_group_name(name: str) -> str:
    if not name:
        return "Modelos"
    mapped = GROUP_NAME_MAP.get(name.strip().lower())
    if mapped:
        return mapped
    match = re.fullmatch(r"(.+?)\s+models", name.strip(), flags=re.IGNORECASE)
    if match:
        prefix = re.sub(r"\band\b", "e", match.group(1).strip(), flags=re.IGNORECASE)
        return f"Modelos {prefix}"
    return name


def _translate_group_description(desc: str) -> str:
    if not desc:
        return ""
    text = desc.strip()
    text = re.sub(
        r"^Models within this group:\s*",
        "Modelos neste grupo: ",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"^Models in this group:\s*",
        "Modelos neste grupo: ",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"^No models in this group\.?$",
        "Nenhum modelo neste grupo.",
        text,
        flags=re.IGNORECASE,
    )
    return text


def _translate_bucket_name(name: str) -> str:
    if not name:
        return "Cota"
    return BUCKET_NAME_MAP.get(name.strip().lower(), name)


def _translate_bucket_description(desc: str) -> str:
    if not desc:
        return ""
    text = desc.strip()

    text = re.sub(
        rf"You have (?:not|n't) used any of your {_LIMIT_PATTERN}\.",
        lambda m: f"Você ainda não usou nada do seu {_translate_limit(m.group(1))}.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You haven't used any of your {_LIMIT_PATTERN}\.",
        lambda m: f"Você ainda não usou nada do seu {_translate_limit(m.group(1))}.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You have used (some|most|almost all|all) of your {_LIMIT_PATTERN},\s*it will fully refresh in ([^.]+)\.",
        lambda m: (
            f"Você usou {QTY_LABELS.get(m.group(1).lower(), m.group(1))} "
            f"{_translate_limit(m.group(2))}; ele será renovado completamente em "
            f"{_translate_duration(m.group(3))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You have used (some|most|almost all|all) of your {_LIMIT_PATTERN},\s*it refreshes in ([^.]+)\.",
        lambda m: (
            f"Você usou {QTY_LABELS.get(m.group(1).lower(), m.group(1))} "
            f"{_translate_limit(m.group(2))}; ele será renovado em "
            f"{_translate_duration(m.group(3))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You have (?:hit|reached) your {_LIMIT_PATTERN},\s*the {_LIMIT_PATTERN} does not currently apply\.",
        lambda m: (
            f"Você atingiu seu {_translate_limit(m.group(1))}; "
            f"o {_translate_limit(m.group(2))} não se aplica no momento."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You have (?:hit|reached) your {_LIMIT_PATTERN},\s*it will fully refresh in ([^.]+)\.",
        lambda m: (
            f"Você atingiu seu {_translate_limit(m.group(1))}; "
            f"ele será renovado completamente em {_translate_duration(m.group(2))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"You have (?:hit|reached) your {_LIMIT_PATTERN},\s*it refreshes in ([^.]+)\.",
        lambda m: (
            f"Você atingiu seu {_translate_limit(m.group(1))}; "
            f"ele será renovado em {_translate_duration(m.group(2))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"Your {_LIMIT_PATTERN} will fully refresh in ([^.]+)\.",
        lambda m: (
            f"Seu {_translate_limit(m.group(1))} será renovado completamente em "
            f"{_translate_duration(m.group(2))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        rf"Your {_LIMIT_PATTERN} refreshes in ([^.]+)\.",
        lambda m: (
            f"Seu {_translate_limit(m.group(1))} será renovado em "
            f"{_translate_duration(m.group(2))}."
        ),
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"It will fully refresh in ([^.]+)\.",
        lambda m: f"Ele será renovado completamente em {_translate_duration(m.group(1))}.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"It refreshes in ([^.]+)\.",
        lambda m: f"Ele será renovado em {_translate_duration(m.group(1))}.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"If on a supported paid plan,\s*you can use AI credits in the interim or upgrade to a higher tier\.",
        "Se estiver em um plano pago compatível, você pode usar créditos de IA enquanto isso ou mudar para um plano superior.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"You can use AI credits in the interim or upgrade to a higher tier\.",
        "Você pode usar créditos de IA enquanto isso ou mudar para um plano superior.",
        text,
        flags=re.IGNORECASE,
    )
    text = re.sub(
        r"You can use AI credits in the interim\.",
        "Você pode usar créditos de IA enquanto isso.",
        text,
        flags=re.IGNORECASE,
    )
    return text


def _translate_error(err: str) -> str:
    if not err:
        return "desconhecido"
    if err.strip().lower() == "unknown error":
        return "erro desconhecido"
    return err


def _parse_iso(ts: str):
    if not ts:
        return None
    try:
        return datetime.fromisoformat(ts.replace("Z", "+00:00"))
    except ValueError:
        return None


def _format_countdown(reset_dt) -> str:
    if reset_dt is None:
        return ""
    secs = int((reset_dt - datetime.now(timezone.utc)).total_seconds())
    if secs <= 0:
        return "renovando..."
    days, rem = divmod(secs, 86400)
    hours, rem = divmod(rem, 3600)
    mins = rem // 60
    if days > 0:
        return f"{days}d {hours}h"
    if hours > 0:
        return f"{hours}h {mins:02d}m"
    if mins > 0:
        return f"{mins}m"
    return "< 1m"


def _format_age(fetched_at: float) -> str:
    if not fetched_at:
        return ""
    age = max(0, int(time.time() - fetched_at))
    if age < 60:
        return f"há {age}s"
    mins, secs = divmod(age, 60)
    if mins < 60:
        return f"há {mins}m {secs:02d}s"
    hours = mins // 60
    return f"há {hours}h"


def _load_data_throttled():
    now = time.time()
    last_check = aui.state.get("quota_last_check", 0.0)
    check_every = max(0.25, float(_cfg("check_interval") or 1.0))
    if now - last_check < check_every:
        return aui.state.get("quota_data")

    aui.state["quota_last_check"] = now
    try:
        st = os.stat(DATA_PATH)
    except OSError:
        return aui.state.get("quota_data")

    mtime = st.st_mtime
    if mtime != aui.state.get("quota_last_mtime"):
        try:
            data = json.loads(DATA_PATH.read_text(encoding="utf-8"))
            aui.state["quota_data"] = data
            aui.state["quota_last_mtime"] = mtime
            aui.state["quota_read_error"] = ""
        except Exception as exc:
            aui.state["quota_read_error"] = str(exc)

    return aui.state.get("quota_data")


def _trigger_refresh():
    try:
        aui.call("service.stop", name=SERVICE_NAME)
        aui.call("service.start", name=SERVICE_NAME)
        aui.state["quota_refresh_requested_at"] = time.time()
        aui.log("Atualizando cota Antigravity...")
    except Exception as exc:
        aui.warn(f"Erro ao atualizar cota: {exc}")


def draw():
    data = _load_data_throttled()

    if ui.button("Atualizar agora"):
        _trigger_refresh()

    ui.same_line()
    show_details = bool(_cfg("show_details"))
    compact_mode = bool(_cfg("compact_mode"))
    ui.text("Detalhes: ON" if show_details else "Detalhes: OFF")

    req_at = aui.state.get("quota_refresh_requested_at", 0.0)
    fetched_at = float(data.get("fetched_at", 0.0)) if isinstance(data, dict) else 0.0
    if req_at > fetched_at and (time.time() - req_at) < 20.0:
        ui.text("Consultando cota em segundo plano...")

    read_err = aui.state.get("quota_read_error", "")
    if read_err:
        ui.text(f"Erro ao ler JSON: {read_err}")

    if not data:
        ui.separator()
        ui.text("Carregando cota do Antigravity...")
        ui.text("Aguardando primeira execução do serviço em segundo plano.")
        return

    if not compact_mode:
        status = data.get("status", "unknown")
        fetched_local = data.get("fetched_at_local", "--:--:--")
        age_str = _format_age(fetched_at)
        ui.value("Última leitura", f"{fetched_local} ({age_str})" if age_str else fetched_local)
    else:
        status = data.get("status", "unknown")

    if status != "ok":
        ui.separator()
        ui.text(f"Erro ao consultar cota: {_translate_error(data.get('error', ''))}")
        return

    groups = data.get("groups", [])
    if not groups:
        ui.separator()
        ui.text("Nenhum grupo de cota retornado.")
        return

    for group in groups:
        ui.separator()
        group_name = _translate_group_name(group.get("name", "Modelos"))
        ui.text(group_name)
        if show_details and group.get("description"):
            ui.text(_translate_group_description(group["description"]))

        buckets = list(group.get("buckets", []))
        buckets.sort(key=lambda b: WINDOW_ORDER.get(b.get("window", ""), 99))

        for bucket in buckets:
            window = bucket.get("window", "")
            label = WINDOW_LABELS.get(window, _translate_bucket_name(bucket.get("name", "Cota")))
            disabled = bool(bucket.get("disabled", False))

            if disabled:
                ui.progress(0.0, f"{label}: desativado")
                if show_details and bucket.get("description"):
                    ui.text(_translate_bucket_description(bucket["description"]))
                continue

            frac = float(bucket.get("remaining_fraction", 0.0))
            frac = max(0.0, min(1.0, frac))
            pct = frac * 100.0

            reset_dt = _parse_iso(bucket.get("reset_time", ""))
            countdown = _format_countdown(reset_dt)
            if countdown:
                overlay = f"{label}: {pct:.0f}% restante (renova em {countdown})"
            else:
                overlay = f"{label}: {pct:.0f}% restante"

            ui.progress(frac, overlay)

            if show_details:
                if reset_dt is not None:
                    local_reset = reset_dt.astimezone().strftime("%d/%m/%Y %H:%M")
                    ui.value(f"Renovação ({label})", local_reset)
                if bucket.get("description"):
                    ui.text(_translate_bucket_description(bucket["description"]))


aui.panel("Cota Antigravity", draw)
aui.command("antigravity.quota.refresh", "Atualizar Cota Antigravity", _trigger_refresh)
