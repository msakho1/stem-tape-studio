import { getRequestHeader } from "@tanstack/react-start/server";
import { supabaseAdmin } from "@/integrations/supabase/client.server";
import { LIMITS, limitKey, type LimitName } from "./limits";

// Only this header is trustworthy: x-forwarded-for can be set by the visitor.
export function requestAddress(): string { return getRequestHeader("cf-connecting-ip") ?? "none"; }

/** Counts one attempt atomically. "error" means the counter could not be reached. */
export async function takeAttempt(name: LimitName, address?: string): Promise<"ok" | "limited" | "error"> {
  const { limit, windowSeconds } = LIMITS[name];
  const { data, error } = await supabaseAdmin.rpc("take_request_attempt", { _key: limitKey(name, address), _limit: limit, _window_seconds: windowSeconds });
  if (error) { console.error("attempt limit failed", name, error.message); return "error"; }
  return data === true ? "ok" : "limited";
}

/** Public actions: refuse only when the limit is reached; a counter outage must not block sales or messages. */
export async function allowPublic(name: Exclude<LimitName, "ownerAddress" | "ownerAll">): Promise<boolean> {
  return (await takeAttempt(name, requestAddress())) !== "limited";
}

/** After a correct owner password: forget this address's count and give the shared attempt back. */
export async function clearOwnerAttempts(address: string): Promise<void> {
  await supabaseAdmin.from("request_attempts").delete().eq("key", limitKey("ownerAddress", address));
  await supabaseAdmin.rpc("return_request_attempt", { _key: limitKey("ownerAll") });
}
