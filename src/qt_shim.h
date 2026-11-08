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
typedef int (*gd_filter_fn)(int folder, int id, const char *rules, int len,
                            int *destination, int *read, int *priority,
                            int *label);
typedef int (*gd_last_id_fn)(int folder);
typedef int (*gd_compose_fn)(int out_box, const char *sheet, int len, int queue,
                             int encrypt, int sign, int kind, int origin_folder,
                             int origin_id, int draft, char *status, int cap);
typedef int (*gd_id_of_fn)(int folder, int row);
typedef int (*gd_row_of_fn)(int folder, int id);

/* Runs the interface until its window closes; 0 on a clean exit. */
int gd_run(gd_folder_fn folder, gd_open_fn open, gd_cell_fn cell,
           gd_body_fn body, gd_sort_fn sort, gd_read_fn mark_read,
           gd_id_of_fn id_of, gd_row_of_fn row_of, gd_move_fn move,
           gd_commit_fn commit, gd_empty_fn empty, gd_log_fn log,
           gd_set_fn priority, gd_set_fn label, gd_text_fn decrypt,
           gd_text_fn sender, gd_text_fn key_of, gd_header_fn header,
           gd_text_fn plain, gd_text_fn sheet, gd_compose_fn compose,
           gd_filter_fn filter, gd_last_id_fn last_id);

#ifdef __cplusplus
}
#endif

#endif
