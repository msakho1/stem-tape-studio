# Stem Tape checkout verification — 2026-12-07

## Confirmed account and catalog

The connected account reports `display_name: STEM TAPE`, `country: US`, and `charges_enabled: true`. Its configured secret and publishable keys are both live. No secret values were written into source or this report.

The physical-device product is `prod_VlR4CwPerfg5MY`; its stored Price is `price_1UjuBvBiGQjNxzb7Zm8Qx6WG`:

```text
unit_amount: 17500
currency: usd
tax_behavior: inclusive
type: one_time
livemode: true
tax_code: txcd_34010002 (Digital Music Players; owner-approved)
```

Support uses a separate product, `prod_VlRDwvZdmurNcw`, with stored $6, $10 and $25 prices. Custom amounts create a stored Price with an amount-specific idempotency key rather than inline Checkout `price_data`.

## Shipping

Shippo was connected through the project connector gateway; the generated app credential path returned HTTP 200. Requests originate from 276 Fifth Avenue, New York, NY 10001, US. The merchant confirmed a 4 × 4 × 3 inch package weighing 0.18 lb.

The actual browser flow returned these lowest-price options for the verification destination at the same New York street address:

```text
USPS Ground Advantage: $6.29, estimated 2 business days
UPS Ground Saver: $6.39, estimated 2 business days
UPS Ground: $8.00, estimated 1 business day
```

These are measured quotes for that destination, not fixed shipping charges or delivery guarantees. No label was purchased.

## On-site payment and verification

Desktop and mobile browser checks exercised the shop purchase link, address entry, real Shippo rates, shipping selection and the real Stripe Payment Element. The user remains on `/checkout`; a bank's required verification may still involve an external approval flow.

The resulting unpaid device Checkout Session was read back from Stripe:

```text
amount_total: 18129
payment_status: unpaid
ui_mode: elements
collected_information.shipping_details.address.country: US
```

The server chooses the fixed device Price and retrieves the quoted Shippo shipment again. It rejects different origins/packages, non-US destinations, stale quotes and test shipping quotes used with live payments. Shipping details are server-only updates, so the Payment Element cannot replace the quoted delivery address.

Browser checks also exercised the $6 contribution, $10/$25 selection and a custom $12.34 contribution; real Stripe card fields were visibly present. Changing a contribution returns to the amount selector. Neither a device nor support payment was submitted.

Real unpaid sessions render “Payment not completed” and “Contribution not completed”; using a device session on the support completion page is rejected. Public completion responses contain only payment status, amount and currency, never buyer details.

## Tax and fulfillment limitations

The owner-approved head-office address was saved to Stripe Tax and `status` became `active`. The account has no active tax registrations, and the owner confirmed they are not registered yet. No registrations were created. Stripe Tax does not collect tax in a jurisdiction until the seller adds a registration there. The app enables `automatic_tax` for hardware checkout; this is not merchant-of-record tax filing/remittance. Tax obligations must be resolved by the owner before relying on this checkout for compliant sales.

Project support is presented as voluntary support, not tax-deductible charitable giving, a hardware purchase or services sold to the supporter. It uses a separate contribution flow without hardware shipping/tax configuration.

Stripe retains payments, customer contact and delivery information. Fulfillment is manual; the app does not purchase labels, maintain stock, create an order database, or implement webhook-driven fulfillment. The owner must fulfill confirmed paid orders from Stripe, not from visits to the completion page.

Final regression suite: **766 tests passed across 70 files**. Commerce coverage includes fixed and custom contribution amounts, quote expiration, package/origin validation, US-only delivery, server-selected prices and unpaid-session handling. Browser checks also proved malformed ZIP codes are rejected, payment requires a shipping selection, and editing delivery preserves fields while invalidating the quote. The newest build entry reports `build OK`.

No real charge, test-card payment, published deployment or physical shipment was verified. Test payment completion requires test credentials/catalog, because the connected account is currently live. The code has not been published by this work.