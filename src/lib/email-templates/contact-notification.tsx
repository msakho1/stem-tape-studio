import React from 'react'
import { Body, Button, Container, Head, Heading, Hr, Html, Preview, Text } from '@react-email/components'
import type { TemplateEntry } from './registry'

interface Props {
  kind?: string
  name?: string
  email?: string
  message?: string
  context?: string
  report?: string
  replyUrl?: string
}

const ContactNotification = ({ kind, name, email, message, context, report, replyUrl }: Props) => {
  const label = kind === 'bug' ? 'Bug report' : kind === 'uploader' ? 'Uploader issue' : 'Contact message'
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
          {replyUrl ? <Button href={replyUrl} style={button}>Reply from STEM TAPE</Button> : null}
          {context ? (<><Hr style={hr} /><Text style={meta}>Context: {context}</Text></>) : null}
          {report ? (<><Hr style={hr} /><Text style={meta}>Diagnostic report (sanitized):</Text><Text style={pre}>{report}</Text></>) : null}
        </Container>
      </Body>
    </Html>
  )
}

export const template = {
  component: ContactNotification,
  subject: (d: Record<string, any>) => `${d['kind'] === 'bug' ? 'Bug report' : d['kind'] === 'uploader' ? 'Uploader issue' : 'Contact'}: ${d['email'] ?? 'new message'}`,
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
const pre = { fontSize: '10px', color: '#333333', whiteSpace: 'pre-wrap' as const, wordBreak: 'break-all' as const }
const button = { backgroundColor: '#111111', color: '#ffffff', padding: '12px 18px', fontSize: '12px', letterSpacing: '0.12em', textDecoration: 'none', display: 'inline-block', margin: '8px 0' }
const hr = { borderColor: '#dddddd' }
