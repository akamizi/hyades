Fixed:
- A message read and then moved to another mailbox of the same account, by hand or by the filters, came back from the server unread at the next check, and was counted as new mail ("2 new messages") though there was none. Read or unread now goes to the server just before the move, which carries it.
- "N new messages" after a check counts only the unread messages fetched.
