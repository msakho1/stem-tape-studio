# Ship orders with tracking from the new-order email

## How it works for you
1. A new order arrives and you get the "New SP-1 order" email, as today.
2. The email now has a **"Add tracking & notify buyer"** button.
3. The button opens a locked page for that order. You enter your password once on that device.
4. The page shows the order (number, buyer, ship-to address, total). You paste the tracking number and pick the carrier (USPS, UPS, FedEx, DHL).
5. You press **Send tracking**. The buyer immediately gets a "Your SP-1 has shipped" email with the tracking number and a link to track it.
6. The order page then shows "Shipped · tracking sent". Opening it again lets you correct the number and resend.

A plain `/orders` page behind the same password lists recent paid orders and shows which ones are already shipped. It covers orders where the email got lost.

You can't reply to the email itself to send tracking, because email replies don't reach the site. The button in the email is the shortest way to do it.

## Security
- One owner password. You choose it and store it as a private project secret, never in the code.
- Each order link in the email carries a signature tied to that one order, so links can't be guessed or edited to reach another order. A link alone isn't enough without the password.
- After the password is entered, the site keeps a signed session for 30 days on that browser.
- Failed password attempts are slowed down.

## Where the data lives
The tracking number and carrier are saved on the Stripe payment, in its built-in shipping tracking field. That keeps Stripe as the single record for orders, with no second order list for the site to keep in sync. You'll also see the tracking number in your Stripe account.

## Technical details
- Secrets: `ADMIN_PASSWORD` (user enters it in the secure form) and `ORDER_LINK_SECRET` (generated) for HMAC-SHA256 order-link tokens and session cookie signing.
- `order-notification` template gains `manageUrl = https://stemtape.com/orders/<sessionId>?t=<hmac(sessionId)>`.
- Routes: `src/routes/orders.tsx` (gated list), `src/routes/orders.$sessionId.tsx` (detail + form). Server functions in `src/lib/orders.functions.ts` and `src/lib/orders.server.ts`. The page is noindex and has no header link.
- Login server fn compares the password in constant time and sets an HttpOnly, Secure, SameSite=Lax signed cookie (30 days). Every order server fn checks the cookie, and the detail fn also checks the link token.
- List: Stripe `GET /v1/checkout/sessions` filtered to paid sessions with `metadata.project=stem-tape` and the SP-1 price. Detail: retrieve the session with its payment_intent expanded.
- Save: `POST /v1/payment_intents/{id}` with `shipping[carrier]`, `shipping[tracking_number]` and the existing shipping name and address resent. Also add `metadata.shipped_at`.
- New template `order-shipped` goes to the buyer's checkout email, with a carrier tracking URL (USPS, UPS, FedEx, DHL). The idempotency key is `order-shipped-<sessionId>-<tracking>`, so re-sending the same number won't duplicate it and a corrected number sends once.
- Tests: token sign/verify (tampered token or different order rejected), wrong password rejected, tracking URL per carrier.
- AGENTS.md rule: owner order tools are password-gated and Stripe stays the record of shipments.

## Optional ideas
- Paste a Shippo label's tracking automatically instead of typing it.
- A "delivered" follow-up email.
