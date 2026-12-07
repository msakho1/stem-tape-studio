import React from 'react'
import { Body, Container, Head, Heading, Hr, Html, Preview, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props {
  kind?: string
  name?: string
  email?: string
  message?: string
  context?: string
}

const ContactNotification = ({ kind, name, email, message, context }: Props) => {
  const label = kind === 'bug' ? 'Bug report' : 'Contact message'
  return (
    <Html lang="en" dir="ltr">
      <Head />
      <Preview>{`${label} from ${email ?? 'a visitor'}`}</Preview>
      <Body style={main}>
        <Container style={container}>
          <Text style={eyebrow}>STEM TAPE</Text>
          <Heading style={h1}>New {label.toLowerCase()}</Heading>
          <Text style={meta}>From: {name || 'Anonymous'} &lt;{email ?? 'unknown'}&gt;</Text>
          <Hr style={hr} />
          <Text style={body}>{message ?? ''}</Text>
          {context ? (<><Hr style={hr} /><Text style={meta}>Context: {context}</Text></>) : null}
        </Container>
      </Body>
    </Html>
  )
}

export const template = {
  component: ContactNotification,
  subject: (d: Record<string, any>) => `${d['kind'] === 'bug' ? 'Bug report' : 'Contact'}: ${d['email'] ?? 'new message'}`,
  displayName: 'Contact / bug report notification',
  to: 'Mounirsakho01@gmail.com',
  previewData: { kind: 'bug', name: 'Jane', email: 'jane@example.com', message: 'Upload stalls at 80%.', context: 'st79 · Chrome 131' },
} satisfies TemplateEntry

const main = { backgroundColor: '#ffffff', fontFamily: 'Menlo, Consolas, monospace' }
const container = { padding: '24px 28px', maxWidth: '560px' }
const eyebrow = { fontSize: '10px', letterSpacing: '0.24em', color: '#777777', margin: 0 }
const h1 = { fontSize: '18px', color: '#111111', margin: '8px 0 12px' }
const meta = { fontSize: '12px', color: '#555555' }
const body = { fontSize: '14px', color: '#111111', whiteSpace: 'pre-wrap' as const, lineHeight: '1.5' }
const hr = { borderColor: '#dddddd' }
