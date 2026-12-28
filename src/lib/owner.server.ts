import { useSession } from "@tanstack/react-start/server";
import { createHash } from "node:crypto";
import { passwordMatches } from "@/orders/tracking";
import { clearOwnerAttempts, requestAddress, takeAttempt } from "./limits.server";

// Owner session shared by /orders and /messages. `v` is a hash of the password that
// unlocked it, so changing ADMIN_PASSWORD ends every existing session.
type OwnerSession = { owner?: boolean; v?: string };
const MIN_PASSWORD = 12;

function sessionConfig() {
  return {
    password: process.env["ORDER_LINK_SECRET"]!, name: "st-owner", maxAge: 60 * 60 * 24 * 30,
    cookie: { httpOnly: true, secure: true, sameSite: "none" as const, path: "/" },
  };
}
function passwordVersion(): string | null {
  const p = process.env["ADMIN_PASSWORD"];
  return p && p.length >= MIN_PASSWORD ? createHash("sha256").update(p, "utf8").digest("hex") : null;
}

export async function isOwner(): Promise<boolean> {
  const v = passwordVersion();
  const { data } = await useSession<OwnerSession>(sessionConfig());
  return !!v && data.owner === true && data.v === v;
}

export async function unlockOwner(password: string): Promise<{ ok: true } | { ok: false; reason: "wrong" | "limited" }> {
  const expected = process.env["ADMIN_PASSWORD"];
  const v = passwordVersion();
  if (!expected || !v) throw new Error("Owner password is missing or shorter than 12 characters.");
  // Every check costs an attempt first, counted in one database step; a counter failure refuses too.
  const address = requestAddress();
  if ((await takeAttempt("ownerAddress", address)) !== "ok") return { ok: false, reason: "limited" };
  if ((await takeAttempt("ownerAll")) !== "ok") return { ok: false, reason: "limited" };
  if (!passwordMatches(password, expected)) return { ok: false, reason: "wrong" };
  await clearOwnerAttempts(address);
  await (await useSession<OwnerSession>(sessionConfig())).update({ owner: true, v });
  return { ok: true };
}

export async function lockOwner(): Promise<void> {
  await (await useSession<OwnerSession>(sessionConfig())).clear();
}
