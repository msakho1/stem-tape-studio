# Report a bug / Contact us

## What you get
- A new "Contact" page, linked from the site footer area under the header on every page (header tab order stays FIRMWARE, UPLOADER, BUY AN SP-1, ABOUT).
- One simple form: type (Bug report / Contact), name (optional), email, message (bug reports also get an optional "SP-1 firmware / browser" field).
- Each submission is saved in Lovable Cloud. You can read them under More → Database → contact_submissions.
- Mounirsakho01@gmail.com gets an email for every new submission once your email domain is set up (stemtape.com, sending from e.g. notify.stemtape.com).

## Steps
1. Enable Lovable Cloud.
2. Create the `contact_submissions` table (id, created_at, kind, name, email, message, context). Row-level security on; visitors cannot read, edit or delete anything. Inserts happen only from server code.
3. Build the `/contact` page in the site's existing style, with a confirmation message after sending and clear errors.
4. Server function validates input (lengths, email format, simple honeypot field against spam), saves the row, then sends the owner notification.
5. Set up the email domain for stemtape.com (setup dialog), then add one owner-notification email template sent to Mounirsakho01@gmail.com, containing the type, sender email and message.
6. Test: submit once, confirm the row is stored and the email was sent, then delete only that test row.

## Technical details
- Server fn `submitContact` in `src/lib/contact.functions.ts`, zod schema, inserts with the server-side client in `contact.server.ts`.
- Migration: CREATE TABLE + GRANT ALL to service_role only + ENABLE RLS, no anon/authenticated policies.
- Email: `email_domain--scaffold_transactional_email_templates`, template `contact-notification` with fixed `to`, idempotency key `contact-notify-<id>`. The visitor's email is used for reply-to text in the body only.
- Until the domain verifies, submissions are still stored; emails begin after verification.
