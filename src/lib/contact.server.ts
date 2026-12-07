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
  return data.id as string;
}
