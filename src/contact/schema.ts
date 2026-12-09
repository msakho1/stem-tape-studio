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

export const MAX_REPORT_CHARS = 400_000;
export const uploaderReportSchema = z.object({
  description: z.string().trim().min(1, "Describe the issue.").max(5000, "Keep the description under 5,000 characters."),
  email: z.union([z.literal(""), z.string().trim().email("Enter a valid email address.").max(254)]).optional().default(""),
  report: z.string().min(2).max(MAX_REPORT_CHARS, "The diagnostic report is too large to send."),
  website: z.string().max(0).optional().default(""),
});
export type UploaderReportInput = z.input<typeof uploaderReportSchema>;
