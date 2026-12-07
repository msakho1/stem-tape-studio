import { z } from "zod";

export const contactSchema = z.object({
  kind: z.enum(["bug", "contact"]),
  name: z.string().trim().max(100).optional().default(""),
  email: z.string().trim().email("Enter a valid email address.").max(254),
  message: z.string().trim().min(1, "Write a message.").max(5000, "Keep the message under 5,000 characters."),
  context: z.string().trim().max(500).optional().default(""),
  website: z.string().max(0).optional().default(""), // honeypot: must stay empty
});
export type ContactInput = z.input<typeof contactSchema>;
