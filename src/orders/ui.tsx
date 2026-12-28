import { useState } from "react";
import { useMutation } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { unlockOrders } from "@/lib/orders.functions";

export const input = "mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 font-mono text-sm normal-case tracking-normal";
export const label = "block font-mono text-[10px] uppercase tracking-[0.12em]";

export function Unlock({ onDone, title = "Orders · locked" }: { onDone: () => void; title?: string }) {
  const call = useServerFn(unlockOrders);
  const m = useMutation({ mutationFn: call });
  const [err, setErr] = useState("");
  return (
    <form className="mx-auto mt-16 max-w-sm space-y-4" onSubmit={async (e) => {
      e.preventDefault(); setErr("");
      const r = await m.mutateAsync({ data: { password: String(new FormData(e.currentTarget).get("password") ?? "") } });
      if (r.ok) onDone(); else setErr(r.reason === "limited" ? "Too many attempts. Wait 15 minutes and try again." : "Wrong password.");
    }}>
      <h1 className="font-mono text-sm uppercase tracking-[0.24em]">{title}</h1>
      <label className={label}>Password<input name="password" type="password" autoComplete="current-password" className={input} required /></label>
      {err ? <p role="alert" className="font-mono text-xs text-red-700">{err}</p> : null}
      <button className="st-btn w-full" disabled={m.isPending}>{m.isPending ? "Checking…" : "Unlock"}</button>
    </form>
  );
}
