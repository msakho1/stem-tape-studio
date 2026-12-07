import React from 'react'
import { Body, Container, Head, Heading, Hr, Html, Link, Preview, Section, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props {
  orderNumber?: string
  name?: string
  itemTotal?: string
  shipping?: string
  total?: string
  shipTo?: string[]
}

const OrderConfirmation = ({ orderNumber, name, itemTotal, shipping, total, shipTo }: Props) => (
  <Html lang="en" dir="ltr">
    <Head />
    <Preview>Your SP-1 order is confirmed{orderNumber ? ` (#${orderNumber})` : ''}</Preview>
    <Body style={main}>
      <Container style={container}>
        <Text style={eyebrow}>STEM TAPE</Text>
        <Heading style={h1}>Order confirmed</Heading>
        <Text style={body}>{name ? `Thanks, ${name}.` : 'Thank you.'} Your payment went through and your SP-1 is reserved.</Text>
        {orderNumber ? <Text style={meta}>Order #{orderNumber}</Text> : null}
        <Hr style={hr} />
        <Section>
          <Text style={row}>Teenage Engineering SP-1 — Powered by STEM TAPE · {itemTotal ?? ''}</Text>
          <Text style={row}>Shipping · {shipping ?? ''}</Text>
          <Text style={{ ...row, fontWeight: 700 }}>Total paid · {total ?? ''}</Text>
        </Section>
        {shipTo && shipTo.length ? (<><Hr style={hr} /><Text style={label}>SHIPPING TO</Text>{shipTo.map((l, i) => <Text key={i} style={addr}>{l}</Text>)}</>) : null}
        <Hr style={hr} />
        <Text style={body}>Every unit is individually configured with the latest STEM TAPE firmware and tested before it ships. You will receive a tracking number once it is on its way.</Text>
        <Text style={meta}>Questions? <Link href="https://stemtape.com/contact" style={link}>stemtape.com/contact</Link></Text>
      </Container>
    </Body>
  </Html>
)

export const template = {
  component: OrderConfirmation,
  subject: (d: Record<string, any>) => d['orderNumber'] ? `Your SP-1 order is confirmed (#${d['orderNumber']})` : 'Your SP-1 order is confirmed',
  displayName: 'SP-1 order confirmation',
  previewData: { orderNumber: 'ST-8F2K4Q', name: 'Jane', itemTotal: '$175.00', shipping: '$5.46', total: '$180.46', shipTo: ['Jane Doe', '276 Fifth Avenue', 'New York, NY 10001'] },
} satisfies TemplateEntry

const main = { backgroundColor: '#ffffff', fontFamily: 'Menlo, Consolas, monospace' }
const container = { padding: '24px 28px', maxWidth: '560px' }
const eyebrow = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: 0 }
const h1 = { fontSize: '20px', color: '#111111', margin: '8px 0 12px', textTransform: 'uppercase' as const, letterSpacing: '0.08em' }
const body = { fontSize: '14px', color: '#111111', lineHeight: '1.5' }
const meta = { fontSize: '12px', color: '#555555' }
const row = { fontSize: '13px', color: '#111111', margin: '4px 0' }
const label = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: '0 0 4px' }
const addr = { fontSize: '13px', color: '#111111', margin: 0 }
const hr = { borderColor: '#dddddd' }
const link = { color: '#111111', textDecoration: 'underline' }
