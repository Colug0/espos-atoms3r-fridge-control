// SPDX-FileCopyrightText: 2026 Thomas Christoffel
// SPDX-License-Identifier: Apache-2.0
//
// Hardware page: every reading and the relays, refreshed once a second from
// GET /api/v1/app/status. The relay buttons switch through the bench
// settings (PUT /api/v1/config, namespace bench), so the firmware's
// safeguards stay: the switches turn off after bench.minutes and at every
// restart, and the controller then takes over afresh.
import { useEffect, useRef, useState } from "preact/hooks";
import { errText, get, put, type ConfigDoc } from "../../../espos/ui/src/api";
import { Msg } from "../../../espos/ui/src/app";

interface Sensor {
  id: string | null;
  assigned: boolean;
  present: boolean;
  tempC: number | null;
  ageS: number | null;
}

type AlarmLevel = "normal" | "warn" | "alarm";

interface Status {
  uptimeS: number;
  heap: { internalFree: number; internalMin: number };
  relays: { k1: boolean; k2: boolean };
  bench: { on: boolean; leftS: number };
  control: { stage: string; reason: string; demand: boolean; setpointC: number };
  sensors: { box: Sensor; evapIn: Sensor; evapOut: Sensor };
  bus: string[];
  alarms: Record<string, AlarmLevel>;
}

const ROLES: { key: keyof Status["sensors"]; title: string }[] = [
  { key: "box", title: "Box air" },
  { key: "evapIn", title: "Evaporator inlet" },
  { key: "evapOut", title: "Evaporator outlet" },
];

const POLL_MS = 1000;

function mmss(s: number): string {
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}

function uptime(s: number): string {
  const d = Math.floor(s / 86400);
  const h = Math.floor((s % 86400) / 3600);
  const m = Math.floor((s % 3600) / 60);
  return d > 0 ? `${d} d ${h} h` : h > 0 ? `${h} h ${m} min` : `${m} min ${s % 60} s`;
}

function Badge({ kind, children }: { kind: "ok" | "warn" | "bad" | "muted"; children: preact.ComponentChildren }) {
  return <span class={`badge ${kind}`}>{children}</span>;
}

function Line({ k, children }: { k: string; children: preact.ComponentChildren }) {
  return (
    <div class="row" style="margin:.25rem 0">
      <span class="muted" style="width:9rem">{k}</span>
      <span>{children}</span>
    </div>
  );
}

function RelayButton({ name, title, on, onLabel, offLabel, busy, onClick }: {
  name: string;
  title: string;
  on: boolean;
  onLabel: string;
  offLabel: string;
  busy: boolean;
  onClick: () => void;
}) {
  const style = on
    ? "background:var(--accent);color:#fff;border-color:var(--accent)"
    : "";
  return (
    <button type="button" disabled={busy} onClick={onClick} title={`Switch ${name} by hand`}
      style={`min-width:12rem;padding:.8rem 1rem;text-align:left;${style}`}>
      <strong>{name}</strong> · {title}
      <br />
      <span class="small">{on ? `energised: ${onLabel}` : `released: ${offLabel}`}</span>
    </button>
  );
}

function SensorRow({ title, s, live }: { title: string; s: Sensor; live: boolean }) {
  // Without a recent answer from the device no value counts as fresh.
  const fresh = live && s.present && s.ageS !== null && s.ageS < 30;
  const badge = !s.assigned ? <Badge kind="muted">no sensor</Badge>
    : !s.present ? <Badge kind="bad">not on the bus</Badge>
      : fresh ? <Badge kind="ok">ok</Badge> : <Badge kind="warn">no recent value</Badge>;
  return (
    <tr>
      <td>{title}</td>
      <td class="mono" style="text-align:right;font-size:1.2em">
        {s.tempC !== null ? `${s.tempC.toFixed(2)} °C` : "—"}
      </td>
      <td>{badge}</td>
      <td class="mono small">{s.id ?? ""}</td>
      <td class="muted small">{s.ageS !== null ? `${s.ageS} s ago` : ""}</td>
    </tr>
  );
}

export function HardwarePage() {
  const [st, setSt] = useState<Status | null>(null);
  const [cfg, setCfg] = useState<ConfigDoc>({});
  // A failed poll and a failed command are told apart: the next good poll
  // clears only its own message.
  const [pollErr, setPollErr] = useState("");
  const [msg, setMsg] = useState("");
  const [busy, setBusy] = useState(false);
  const [tone, setTone] = useState("");

  // Every status read gets a number; an answer older than one already
  // shown is dropped, so a slow poll cannot undo a command's fresh state.
  const alive = useRef(true);
  const sent = useRef(0);
  const shown = useRef(0);
  const polling = useRef(false);

  async function readStatus(): Promise<void> {
    const n = ++sent.current;
    try {
      const d = await get<Status>("/app/status");
      if (alive.current && n > shown.current) {
        shown.current = n;
        setSt(d);
        setPollErr("");
      }
    } catch (e) {
      if (alive.current && n > shown.current) {
        shown.current = n;
        setPollErr(errText(e));
      }
    }
  }

  useEffect(() => {
    alive.current = true;
    const poll = () => {
      if (polling.current) return; // the last one is still out
      polling.current = true;
      void readStatus().finally(() => { polling.current = false; });
    };
    poll();
    const t = setInterval(poll, POLL_MS);
    void get<ConfigDoc>("/config").then((d) => setCfg(d), (e: unknown) => setMsg(errText(e)));
    return () => { alive.current = false; clearInterval(t); };
  }, []);

  const tones: string[] = (() => {
    try {
      const raw = cfg["sound"]?.["tones"];
      const rows = JSON.parse(typeof raw === "string" ? raw : "[]") as { name?: string }[];
      return rows.map((r) => r.name ?? "").filter((n) => n !== "");
    } catch {
      return [];
    }
  })();
  const fanMode = cfg["fridge"]?.["fan_mode"];
  const benchMinutes = cfg["bench"]?.["minutes"];

  async function bench(patch: Record<string, unknown>) {
    setBusy(true); setMsg("");
    try {
      await put("/config", { bench: patch });
      await readStatus();
    } catch (e) {
      setMsg(errText(e));
    } finally {
      setBusy(false);
    }
  }

  // Switching one relay keeps the other where it is now, so pressing K1
  // does not drop a fan the controller had running.
  function toggle(relay: "k1" | "k2") {
    if (!st) return;
    const k1 = relay === "k1" ? !st.relays.k1 : st.relays.k1;
    const k2 = relay === "k2" ? !st.relays.k2 : st.relays.k2;
    // The bench test is on while a switch is set: it can energise a relay,
    // but not hold both released against the controller.
    if (!st.bench.on && !k1 && !k2) {
      const other = relay === "k1" ? "K2" : "K1";
      setMsg(`The controller holds ${relay.toUpperCase()} energised. By hand it can only be released while ${other} is switched on: press ${other} first.`);
      return;
    }
    void bench({ k1, k2 });
  }

  const onBus = new Set(st ? ROLES.map((r) => st.sensors[r.key].id).filter((id): id is string => id !== null) : []);

  return (
    <>
      <h1>Hardware</h1>
      <Msg text={pollErr && `No answer from the device: ${pollErr}. The values below are old.`} />
      <Msg text={msg} />
      {!st ? <p class="muted">Waiting for the device…</p> : (
        <div class="grid">
          <section class="card wide">
            <h2>
              Relays{" "}
              {st.bench.on
                ? <Badge kind="warn">by hand · {mmss(st.bench.leftS)} left</Badge>
                : <Badge kind="ok">controller</Badge>}
            </h2>
            <div class="row">
              <RelayButton name="K1" title="compressor" on={st.relays.k1} busy={busy}
                onLabel="compressor blocked" offLabel="compressor allowed" onClick={() => toggle("k1")} />
              <RelayButton name="K2" title="evaporator fan" on={st.relays.k2} busy={busy}
                onLabel="fan on" offLabel="fan off" onClick={() => toggle("k2")} />
              {st.bench.on && (
                <button type="button" disabled={busy} onClick={() => void bench({ k1: false, k2: false })}>
                  Back to the controller
                </button>
              )}
            </div>
            <p class="muted small">
              A press switches the relay by hand (bench test) and keeps the other one as it is. The test ends
              by itself after {typeof benchMinutes === "number" ? `${benchMinutes} min` : "bench.minutes"}, at
              every restart, and when both relays are released; the controller then starts afresh.
            </p>
          </section>

          <section class="card wide">
            <h2>Temperatures</h2>
            <table style="width:100%;border-collapse:collapse">
              <tbody>
                {ROLES.map((r) => <SensorRow key={r.key} title={r.title} s={st.sensors[r.key]} live={pollErr === ""} />)}
              </tbody>
            </table>
            <Line k="On the bus">
              {st.bus.length === 0 ? <span class="muted">no DS18B20 found</span>
                : st.bus.map((id) => (
                  <span key={id} class="mono small" style="margin-right:1rem">
                    {id}{!onBus.has(id) && <> <Badge kind="muted">no role</Badge></>}
                  </span>
                ))}
            </Line>
          </section>

          <section class="card">
            <h2>Controller</h2>
            <Line k="Stage">{st.control.stage}</Line>
            <Line k="Reason">{st.control.reason}</Line>
            <Line k="Cooling wanted">{st.control.demand ? "yes" : "no"}</Line>
            <Line k="Setpoint">{st.control.setpointC.toFixed(1)} °C</Line>
            <Line k="Fan mode">{typeof fanMode === "string" ? fanMode : "…"}</Line>
          </section>

          <section class="card">
            <h2>Alarms</h2>
            {Object.entries(st.alarms).map(([key, level]) => (
              <Line key={key} k={key}>
                <Badge kind={level === "alarm" ? "bad" : level === "warn" ? "warn" : "ok"}>{level}</Badge>
              </Line>
            ))}
          </section>

          <section class="card">
            <h2>Buzzer</h2>
            <div class="row">
              <select aria-label="Tune" value={tone} onChange={(e) => setTone((e.target as HTMLSelectElement).value)}>
                <option value="">Pick a tune…</option>
                {tones.map((n) => <option key={n} value={n}>{n}</option>)}
              </select>
              <button type="button" disabled={busy || tone === ""} onClick={() => void bench({ tone })}>Play</button>
            </div>
          </section>

          <section class="card">
            <h2>Device</h2>
            <Line k="Up">{uptime(st.uptimeS)}</Line>
            <Line k="Internal RAM">
              {(st.heap.internalFree / 1024).toFixed(1)} KB free{" "}
              <span class="muted">· lowest {(st.heap.internalMin / 1024).toFixed(1)} KB</span>
            </Line>
          </section>
        </div>
      )}
    </>
  );
}
