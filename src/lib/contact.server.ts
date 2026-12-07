import { supabaseAdmin } from "@/integrations/supabase/client.server";
import type { z } from "zod";
import type { contactSchema } from "@/contact/schema";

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
    await sendTemplateEmail("contact-notification", "Mounirsakho01@gmail.com", {
      templateData: { kind: input.kind, name: input.name, email: input.email, message: input.message, context: input.context },
      idempotencyKey: `contact-notification-${id}`,
    });
  } catch (e) {
    // The submission is already stored; a notification failure must not lose it.
    console.error("contact notification failed", e);
  }
  return id;
}
