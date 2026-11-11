Fixed since beta7:
- A mailing-list message whose Subject, rather than its From or Date, lay past the first 16 KB of its header was still listed without a subject. Every mailbox's summary is now read again once, after the update, so that whatever was read from a cut header (subject, priority, label, attachments) is put right.
