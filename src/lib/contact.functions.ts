import { createServerFn } from "@tanstack/react-start";
import { contactSchema } from "@/contact/schema";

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
