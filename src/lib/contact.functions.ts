import { createServerFn } from "@tanstack/react-start";
import { contactSchema, uploaderReportSchema } from "@/contact/schema";

export const submitContact = createServerFn({ method: "POST" })
  .inputValidator((data) => contactSchema.parse(data))
  .handler(async ({ data }) => {
    const { saveContact } = await import("./contact.server");
    try {
      await saveContact(data);
      return { ok: true as const };
    } catch (e) {
      console.error("contact submit failed", e instanceof Error ? e.message : e);
      return { ok: false as const, message: "Your message could not be sent. Please try again." };
    }
  });

export const submitUploaderReport = createServerFn({ method: "POST" })
  .inputValidator((data) => uploaderReportSchema.parse(data))
  .handler(async ({ data }) => {
    const { saveUploaderReport } = await import("./contact.server");
    try {
      const id = await saveUploaderReport(data);
      return { ok: true as const, id };
    } catch (e) {
      console.error("uploader report failed", e instanceof Error ? e.message : e);
      return { ok: false as const, message: "Your report could not be sent. Please try again." };
    }
  });
