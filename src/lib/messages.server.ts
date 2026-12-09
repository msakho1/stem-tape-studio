import { supabaseAdmin } from "@/integrations/supabase/client.server";

export type MessageDto = {
  id: string; createdAt: string; kind: string; name: string | null; email: string; message: string; context: string | null;
  replies: { id: string; createdAt: string; body: string; emailed: boolean }[];
};

export async function getMessage(id: string): Promise<MessageDto | null> {
  const { data, error } = await supabaseAdmin.from("contact_submissions").select("id, created_at, kind, name, email, message, context").eq("id", id).maybeSingle();
  if (error) throw new Error(error.message);
  if (!data) return null;
  const { data: replies, error: e2 } = await supabaseAdmin.from("contact_replies").select("id, created_at, body, emailed").eq("submission_id", id).order("created_at");
  if (e2) throw new Error(e2.message);
  return {
    id: data.id, createdAt: data.created_at, kind: data.kind, name: data.name, email: data.email, message: data.message, context: data.context,
    replies: (replies ?? []).map((r) => ({ id: r.id, createdAt: r.created_at, body: r.body, emailed: r.emailed })),
  };
}

/** Stores the reply, then emails it from the app's notify sender. */
export async function replyToMessage(id: string, body: string) {
  const msg = await getMessage(id);
  if (!msg) return { ok: false as const, message: "This message no longer exists." };
  if (!msg.email) return { ok: false as const, message: "The sender left no email address, so a reply cannot be sent." };
  const { data, error } = await supabaseAdmin.from("contact_replies").insert({ submission_id: id, body }).select("id").single();
  if (error) throw new Error(error.message);
  const { sendTemplateEmail } = await import("@/lib/email-templates/send-email");
  try {
    const r = await sendTemplateEmail("contact-reply", msg.email, {
      templateData: { name: msg.name ?? undefined, reply: body, original: msg.message.slice(0, 2000) },
      idempotencyKey: `contact-reply-${data.id}`,
    });
    if (!r.sent) return { ok: false as const, message: "Reply saved, but this address has unsubscribed from STEM TAPE emails, so it was not sent." };
  } catch (e) {
    console.error("contact reply email failed", e instanceof Error ? e.message : e);
    return { ok: false as const, message: "Reply saved, but the email could not be sent. Try again." };
  }
  await supabaseAdmin.from("contact_replies").update({ emailed: true }).eq("id", data.id);
  return { ok: true as const };
}

export async function messageLink(id: string) {
  const secret = process.env["ORDER_LINK_SECRET"];
  if (!secret) return undefined;
  const { signMessage } = await import("@/orders/tracking");
  return `https://stemtape.com/messages/${id}?t=${signMessage(id, secret)}`;
}
