import React from 'react'
import { Body, Button, Container, Head, Heading, Hr, Html, Preview, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props {
  orderNumber?: string
  buyerName?: string
  buyerEmail?: string
  total?: string
  shipping?: string
  shipTo?: string[]
  sessionId?: string
  manageUrl?: string
}

const OrderNotification = ({ orderNumber, buyerName, buyerEmail, total, shipping, shipTo, sessionId, manageUrl }: Props) => (
  <Html lang="en" dir="ltr">
    <Head />
    <Preview>{`New SP-1 order ${orderNumber ?? ''} · ${total ?? ''}`}</Preview>
    <Body style={main}>
      <Container style={container}>
        <Text style={eyebrow}>STEM TAPE</Text>
        <Heading style={h1}>New SP-1 order</Heading>
        <Text style={row}>Order #{orderNumber ?? 'unknown'}</Text>
        <Text style={row}>Buyer: {buyerName || 'Unknown'} &lt;{buyerEmail ?? 'unknown'}&gt;</Text>
        <Text style={row}>Total paid: {total ?? ''} (shipping {shipping ?? ''})</Text>
        <Hr style={hr} />
        <Text style={label}>SHIP TO</Text>
        {(shipTo ?? []).map((l, i) => <Text key={i} style={addr}>{l}</Text>)}
        <Hr style={hr} />
        {manageUrl ? <Button href={manageUrl} style={button}>Add tracking &amp; notify buyer</Button> : null}
        <Text style={meta}>Buy the label in Shippo and ship manually. Stripe checkout: {sessionId ?? ''}</Text>
      </Container>
    </Body>
  </Html>
)

export const template = {
  component: OrderNotification,
  subject: (d: Record<string, any>) => `New SP-1 order ${d['orderNumber'] ?? ''} · ${d['total'] ?? ''}`,
  displayName: 'New order alert (owner)',
  to: 'Mounirsakho01@gmail.com',
  previewData: { orderNumber: 'ST-8F2K4Q', buyerName: 'Jane Doe', buyerEmail: 'jane@example.com', total: '$180.46', shipping: '$5.46', shipTo: ['Jane Doe', '276 Fifth Avenue', 'New York, NY 10001'], sessionId: 'cs_live_…', manageUrl: 'https://stemtape.com/orders' },
} satisfies TemplateEntry

const main = { backgroundColor: '#ffffff', fontFamily: 'Menlo, Consolas, monospace' }
const container = { padding: '24px 28px', maxWidth: '560px' }
const eyebrow = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: 0 }
const h1 = { fontSize: '18px', color: '#111111', margin: '8px 0 12px' }
const row = { fontSize: '13px', color: '#111111', margin: '4px 0' }
const label = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: '0 0 4px' }
const addr = { fontSize: '13px', color: '#111111', margin: 0 }
const meta = { fontSize: '12px', color: '#555555' }
const hr = { borderColor: '#dddddd' }
const button = { backgroundColor: '#111111', color: '#ffffff', padding: '12px 18px', fontSize: '12px', letterSpacing: '0.16em', textTransform: 'uppercase' as const, textDecoration: 'none', margin: '8px 0 12px' }
