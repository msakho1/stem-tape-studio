import { createServerFn } from "@tanstack/react-start";
import { useSession } from "@tanstack/react-start/server";
import { z } from "zod";
import { CARRIERS } from "@/orders/carriers";

type OwnerSession = { owner?: boolean };
function sessionConfig() {
  return {
    password: process.env["ORDER_LINK_SECRET"]!, name: "st-owner", maxAge: 60 * 60 * 24 * 30,
    cookie: { httpOnly: true, secure: true, sameSite: "none" as const, path: "/" },
  };
}
async function isOwner() { return !!(await useSession<OwnerSession>(sessionConfig())).data.owner; }
const sid = z.string().regex(/^cs_(live|test)_[A-Za-z0-9]+$/);

export const unlockOrders = createServerFn({ method: "POST" })
  .inputValidator((d) => z.object({ password: z.string().min(1).max(200) }).parse(d))
  .handler(async ({ data }) => {
    const { passwordMatches } = await import("@/orders/tracking");
    const expected = process.env["ADMIN_PASSWORD"];
    if (!expected) throw new Error("Owner password is not configured.");
    if (!passwordMatches(data.password, expected)) {
      await new Promise((r) => setTimeout(r, 1200)); // slow down guessing
      return { ok: false as const };
    }
    await (await useSession<OwnerSession>(sessionConfig())).update({ owner: true });
    return { ok: true as const };
  });

export const lockOrders = createServerFn({ method: "POST" }).handler(async () => {
  await (await useSession<OwnerSession>(sessionConfig())).clear();
  return { ok: true as const };
});

export const getOrders = createServerFn({ method: "GET" }).handler(async () => {
  if (!(await isOwner())) return { locked: true as const };
  const { listOrders } = await import("./orders.server");
  return { locked: false as const, orders: await listOrders() };
});

export const getOrderDetail = createServerFn({ method: "GET" })
  .inputValidator((d) => z.object({ sessionId: sid, t: z.string().max(200).optional() }).parse(d))
  .handler(async ({ data }) => {
    if (!(await isOwner())) return { locked: true as const };
    const { verifyOrder } = await import("@/orders/tracking");
    const secret = process.env["ORDER_LINK_SECRET"];
    if (!secret || !data.t || !verifyOrder(data.sessionId, data.t, secret)) return { locked: false as const, invalid: true as const };
    const { getOrder } = await import("./orders.server");
    return { locked: false as const, order: await getOrder(data.sessionId) };
  });

export const sendTracking = createServerFn({ method: "POST" })
  .inputValidator((d) => z.object({ sessionId: sid, t: z.string().max(200), carrier: z.enum(CARRIERS), trackingNumber: z.string().trim().min(4).max(64).regex(/^[A-Za-z0-9 -]+$/) }).parse(d))
  .handler(async ({ data }) => {
    if (!(await isOwner())) return { ok: false as const, message: "Your session expired. Unlock the page again." };
    const { verifyOrder } = await import("@/orders/tracking");
    const secret = process.env["ORDER_LINK_SECRET"];
    if (!secret || !verifyOrder(data.sessionId, data.t, secret)) return { ok: false as const, message: "This order link is not valid." };
    const { shipOrder } = await import("./orders.server");
    try {
      const r = await shipOrder(data.sessionId, data.carrier, data.trackingNumber.replace(/\s+/g, ""));
      return { ok: true as const, ...r };
    } catch (e) {
      console.error("send tracking failed", e instanceof Error ? e.message : e);
      return { ok: false as const, message: "Tracking could not be saved. Please try again." };
    }
  });

