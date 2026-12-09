import React from 'react'
import { Body, Container, Head, Heading, Hr, Html, Preview, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props { name?: string; reply?: string; original?: string }

const ContactReply = ({ name, reply, original }: Props) => (
  <Html lang="en" dir="ltr">
    <Head />
    <Preview>A reply from STEM TAPE</Preview>
    <Body style={main}>
      <Container style={container}>
        <Text style={eyebrow}>STEM TAPE</Text>
        <Heading style={h1}>{name ? `Hi ${name},` : 'Hi,'}</Heading>
        <Text style={body}>{reply ?? ''}</Text>
        <Text style={meta}>— STEM TAPE</Text>
        {original ? (<><Hr style={hr} /><Text style={meta}>Your message:</Text><Text style={quote}>{original}</Text></>) : null}
        <Hr style={hr} />
        <Text style={meta}>This address doesn’t receive replies. To write back, use stemtape.com/contact.</Text>
      </Container>
    </Body>
  </Html>
)

export const template = {
  component: ContactReply,
  subject: 'Re: your message to STEM TAPE',
  displayName: 'Reply to a contact message',
  previewData: { name: 'Jane', reply: 'Thanks for the report — fixed in st80.', original: 'Upload stalls at 80%.' },
} satisfies TemplateEntry

const main = { backgroundColor: '#ffffff', fontFamily: 'Menlo, Consolas, monospace' }
const container = { padding: '24px 28px', maxWidth: '560px' }
const eyebrow = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: 0 }
const h1 = { fontSize: '16px', color: '#111111', margin: '8px 0 12px' }
const meta = { fontSize: '12px', color: '#555555' }
const body = { fontSize: '14px', color: '#111111', whiteSpace: 'pre-wrap' as const, lineHeight: '1.5' }
const quote = { fontSize: '12px', color: '#555555', whiteSpace: 'pre-wrap' as const, borderLeft: '2px solid #dddddd', paddingLeft: '10px' }
const hr = { borderColor: '#dddddd' }
