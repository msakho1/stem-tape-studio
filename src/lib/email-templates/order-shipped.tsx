import React from 'react'
import { Body, Button, Container, Head, Heading, Hr, Html, Preview, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props { orderNumber?: string; name?: string; carrier?: string; trackingNumber?: string; trackingUrl?: string; shipTo?: string[] }

const OrderShipped = ({ orderNumber, name, carrier, trackingNumber, trackingUrl, shipTo }: Props) => (
  <Html lang="en" dir="ltr">
    <Head />
    <Preview>Your SP-1 is on its way{trackingNumber ? ` · ${carrier ?? ''} ${trackingNumber}` : ''}</Preview>
    <Body style={main}>
      <Container style={container}>
        <Text style={eyebrow}>STEM TAPE</Text>
        <Heading style={h1}>Your SP-1 has shipped</Heading>
        <Text style={body}>{name ? `Good news, ${name}.` : 'Good news.'} Your SP-1 is configured, tested and on its way.</Text>
        {orderNumber ? <Text style={meta}>Order #{orderNumber}</Text> : null}
        <Hr style={hr} />
        <Text style={label}>TRACKING</Text>
        <Text style={row}>{carrier ?? ''} · {trackingNumber ?? ''}</Text>
        {trackingUrl ? <Button href={trackingUrl} style={button}>Track package</Button> : null}
        {shipTo && shipTo.length ? (<><Hr style={hr} /><Text style={label}>SHIPPING TO</Text>{shipTo.map((l, i) => <Text key={i} style={addr}>{l}</Text>)}</>) : null}
      </Container>
    </Body>
  </Html>
)

export const template = {
  component: OrderShipped,
  subject: (d: Record<string, any>) => d['orderNumber'] ? `Your SP-1 has shipped (#${d['orderNumber']})` : 'Your SP-1 has shipped',
  displayName: 'SP-1 shipped (tracking)',
  previewData: { orderNumber: 'ST-8F2K4Q', name: 'Jane', carrier: 'USPS', trackingNumber: '9400111899223197428490', trackingUrl: 'https://tools.usps.com/go/TrackConfirmAction?tLabels=9400111899223197428490', shipTo: ['Jane Doe', '276 Fifth Avenue', 'New York, NY 10001'] },
} satisfies TemplateEntry

const main = { backgroundColor: '#ffffff', fontFamily: 'Menlo, Consolas, monospace' }
const container = { padding: '24px 28px', maxWidth: '560px' }
const eyebrow = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: 0 }
const h1 = { fontSize: '20px', color: '#111111', margin: '8px 0 12px', textTransform: 'uppercase' as const, letterSpacing: '0.08em' }
const body = { fontSize: '14px', color: '#111111', lineHeight: '1.5' }
const meta = { fontSize: '12px', color: '#555555' }
const row = { fontSize: '14px', color: '#111111', margin: '4px 0 14px' }
const label = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: '0 0 4px' }
const addr = { fontSize: '13px', color: '#111111', margin: 0 }
const hr = { borderColor: '#dddddd' }
const button = { backgroundColor: '#111111', color: '#ffffff', padding: '12px 18px', fontSize: '12px', letterSpacing: '0.16em', textTransform: 'uppercase' as const, textDecoration: 'none' }
