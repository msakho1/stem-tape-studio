import { supabaseAdmin } from "@/integrations/supabase/client.server";
import type { z } from "zod";
import type { contactSchema, uploaderReportSchema } from "@/contact/schema";

export async function saveContact(input: z.output<typeof contactSchema>) {
  const { data, error } = await supabaseAdmin
    .from("contact_submissions")
    .insert({ kind: input.kind, name: input.name || null, email: input.email, message: input.message, context: input.context || null })
    .select("id")
    .single();
  if (error) throw new Error(error.message);
  const id = data.id as string;
  try {
    const { sendTemplateEmail } = await import("@/lib/email-templates/send-email");
    const { messageLink } = await import("@/lib/messages.server");
    await sendTemplateEmail("contact-notification", "Mounirsakho01@gmail.com", {
      templateData: { replyUrl: await messageLink(id), kind: input.kind, name: input.name, email: input.email, message: input.message, context: input.context },
      idempotencyKey: `contact-notification-${id}`,
    });
  } catch (e) {
    // The submission is already stored; a notification failure must not lose it.
    console.error("contact notification failed", e);
  }
  return id;
}

export async function saveUploaderReport(input: z.output<typeof uploaderReportSchema>) {
  let diagnostic: unknown;
  try { diagnostic = JSON.parse(input.report); } catch { throw new Error("report is not valid JSON"); }
  const { data, error } = await supabaseAdmin
    .from("contact_submissions")
    .insert({ kind: "uploader", email: input.email || "", message: input.description, context: "companion uploader", diagnostic: diagnostic as never })
    .select("id")
    .single();
  if (error) throw new Error(error.message);
  const id = data.id as string;
  try {
    const { sendTemplateEmail } = await import("@/lib/email-templates/send-email");
    const { messageLink } = await import("@/lib/messages.server");
    await sendTemplateEmail("contact-notification", "Mounirsakho01@gmail.com", {
      templateData: {
        replyUrl: input.email ? await messageLink(id) : undefined,
        kind: "uploader", email: input.email || undefined, message: input.description,
        context: `submission ${id}`,
        report: input.report.length > 60_000 ? `${input.report.slice(0, 60_000)}\n…[truncated — full report stored with submission ${id}]` : input.report,
      },
      idempotencyKey: `uploader-report-${id}`,
    });
  } catch (e) {
    console.error("uploader report notification failed", e);
  }
  return id;
}
