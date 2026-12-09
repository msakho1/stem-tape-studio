import { createServerFn } from "@tanstack/react-start";
import { useSession } from "@tanstack/react-start/server";
import { z } from "zod";

// Same owner session as /orders (unlocked with ADMIN_PASSWORD).
type OwnerSession = { owner?: boolean };
function sessionConfig() {
  return {
    password: process.env["ORDER_LINK_SECRET"]!, name: "st-owner", maxAge: 60 * 60 * 24 * 30,
    cookie: { httpOnly: true, secure: true, sameSite: "none" as const, path: "/" },
  };
}
async function isOwner() { return !!(await useSession<OwnerSession>(sessionConfig())).data.owner; }
async function validLink(id: string, t: string | undefined) {
  const secret = process.env["ORDER_LINK_SECRET"];
  if (!secret || !t) return false;
  const { verifyMessage } = await import("@/orders/tracking");
  return verifyMessage(id, t, secret);
}

export const getMessageDetail = createServerFn({ method: "GET" })
  .inputValidator((d) => z.object({ id: z.string().uuid(), t: z.string().max(200).optional() }).parse(d))
  .handler(async ({ data }) => {
    if (!(await isOwner())) return { locked: true as const };
    if (!(await validLink(data.id, data.t))) return { locked: false as const, invalid: true as const };
    const { getMessage } = await import("./messages.server");
    const message = await getMessage(data.id);
    if (!message) return { locked: false as const, invalid: true as const };
    return { locked: false as const, message };
  });

export const sendMessageReply = createServerFn({ method: "POST" })
  .inputValidator((d) => z.object({ id: z.string().uuid(), t: z.string().max(200), body: z.string().trim().min(1, "Write a reply.").max(5000) }).parse(d))
  .handler(async ({ data }) => {
    if (!(await isOwner())) return { ok: false as const, message: "Your session expired. Unlock the page again." };
    if (!(await validLink(data.id, data.t))) return { ok: false as const, message: "This message link is not valid." };
    const { replyToMessage } = await import("./messages.server");
    try {
      return await replyToMessage(data.id, data.body);
    } catch (e) {
      console.error("reply failed", e instanceof Error ? e.message : e);
      return { ok: false as const, message: "The reply could not be saved. Please try again." };
    }
  });
