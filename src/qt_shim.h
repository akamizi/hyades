/* The whole of what Ada sees of Qt. */
#ifndef QT_SHIM_H
#define QT_SHIM_H

#ifdef __cplusplus
extern "C" {
#endif

/* Folders, rows and columns count from 0. A text callback writes at most cap
   bytes of UTF-8 into buf, with no terminator, and returns how many. */
typedef int (*gd_folder_fn)(int index, int *depth, char *buf, int cap);
typedef int (*gd_open_fn)(int folder, long *total_k);
typedef int (*gd_cell_fn)(int folder, int row, int column, char *buf, int cap);
typedef int (*gd_body_fn)(int folder, int row, char *buf, int cap);
typedef void (*gd_sort_fn)(int folder, int column, int descending);
typedef void (*gd_read_fn)(int folder, int row, int read);
typedef int (*gd_move_fn)(int folder, int id, int target);
typedef void (*gd_commit_fn)(int folder);
typedef int (*gd_empty_fn)(int folder);
typedef void (*gd_log_fn)(const char *line);
typedef void (*gd_set_fn)(int folder, int row, int value);
typedef int (*gd_text_fn)(int folder, int id, char *buf, int cap);
typedef int (*gd_header_fn)(int folder, int id, const char *name, char *buf,
                            int cap);
typedef int (*gd_last_id_fn)(int folder);
typedef int (*gd_compose_fn)(int out_box, const char *sheet, int len,
                             const char *html, int html_len, int queue,
                             int encrypt, int sign, int kind, int origin_folder,
                             int origin_id, int draft, char *status, int cap);
typedef int (*gd_id_of_fn)(int folder, int row);
typedef int (*gd_row_of_fn)(int folder, int id);
typedef void (*gd_trash_fn)(int folder, int mark_read);
typedef void (*gd_find_start_fn)(const char *query, int len);
typedef int (*gd_find_poll_fn)(char *buf, int cap, int *running);
typedef void (*gd_find_cancel_fn)(void);
typedef int (*gd_id_named_fn)(int folder, const char *name, int len);
typedef int (*gd_absorb_fn)(int folder);
typedef int (*gd_rescan_fn)(void);
/* 1 if the copy waits for the next check, 0 if it could not be kept. */
typedef int (*gd_queue_sent_fn)(int folder, int id, const char *persona, int len);
typedef int (*gd_place_fn)(int folder, char *buf, int cap);
typedef int (*gd_can_hold_fn)(int folder);
typedef int (*gd_make_folder_fn)(int parent, const char *name, int length,
                                 int mailbox);
typedef int (*gd_shown_at_fn)(int position);
typedef int (*gd_claim_fn)(int folder, char *buf, int cap);
typedef void (*gd_send_done_fn)(int folder, int id, int sent);
typedef void (*gd_send_start_fn)(const char *config, int config_len,
                                 const char *items, int items_len);

/* Runs the interface until its window closes; 0 on a clean exit. */
int gd_single_instance(void);
void gd_already_open(void);
int gd_run(gd_folder_fn folder, gd_open_fn open, gd_cell_fn cell,
           gd_body_fn body, gd_sort_fn sort, gd_read_fn mark_read,
           gd_id_of_fn id_of, gd_row_of_fn row_of, gd_move_fn move,
           gd_commit_fn commit, gd_empty_fn empty, gd_log_fn log,
           gd_set_fn priority, gd_set_fn label, gd_text_fn decrypt,
           gd_text_fn sender, gd_text_fn key_of, gd_header_fn header,
           gd_text_fn plain, gd_text_fn sheet, gd_compose_fn compose,
           gd_last_id_fn last_id,
           gd_find_start_fn find_start, gd_find_poll_fn find_poll,
           gd_find_cancel_fn find_cancel, gd_id_named_fn id_named,
           gd_claim_fn claim, gd_send_done_fn send_done,
           gd_send_start_fn send_start, gd_find_poll_fn send_poll,
           gd_find_start_fn imap_start, gd_find_poll_fn imap_poll,
           gd_absorb_fn absorb, gd_rescan_fn rescan, gd_shown_at_fn shown_at,
           gd_can_hold_fn can_hold, gd_make_folder_fn make_folder,
           gd_can_hold_fn can_change, gd_make_folder_fn change_folder,
           gd_can_hold_fn forget, gd_can_hold_fn has_box, gd_can_hold_fn role_of,
           gd_place_fn place, gd_find_start_fn imap_create,
           gd_find_start_fn book_start, gd_find_poll_fn book_poll,
           gd_place_fn book_list, gd_queue_sent_fn queue_sent, gd_text_fn html,
           gd_text_fn images, gd_text_fn attachments, gd_text_fn path,
           gd_can_hold_fn unread, gd_set_fn status, gd_set_fn send_at,
           gd_place_fn due, gd_row_of_fn purge, gd_trash_fn set_trash,
           gd_set_fn star);

#ifdef __cplusplus
}
#endif

#endif
