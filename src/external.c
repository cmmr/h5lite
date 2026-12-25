#include "h5lite.h"

/*
 * Keeps h5lite inside the file it was asked to open.
 *
 * An HDF5 file can name other files, by any path, as the place of an object
 * (external link), of a dataset's values (external storage), or of parts of
 * them (virtual dataset). HDF5 opens what is named as soon as a name is
 * resolved, a value is read or, for some virtual datasets, a size is asked for.
 * So whoever made the file could have h5lite read any file that R can.
 *
 * Unless the `h5lite.external` option is TRUE, nothing here lets it get there:
 *
 *  1. Names are resolved one component at a time (check_path()), looking at
 *     each link before HDF5 may follow it, soft links' own paths included.
 *  2. A dataset's creation properties say where its values are, and reading
 *     those opens nothing. check_dataset() does so before its extent
 *     (H5Dget_space()) or values are asked for.
 *  3. Behind 1, every access property list has a callback that HDF5 runs before
 *     it opens an external link's file, and that refuses. HDF5 doesn't allow
 *     that for its default lists, so h5lite never passes H5P_DEFAULT where a
 *     name is resolved.
 *
 * Files, objects and attributes are therefore only opened by the functions
 * here (or by address or index, within a group already open).
 *
 * What was refused is kept in `refused`. h5_call() turns the R error that
 * follows into one of class `h5lite_external_error`.
 */

static int follow = 0; /* The `h5lite.external` option, read as a file is opened */

hid_t h5_fapl = H5P_DEFAULT;
hid_t h5_lapl = H5P_DEFAULT;
hid_t h5_dapl = H5P_DEFAULT;
hid_t h5_gapl = H5P_DEFAULT;

#define EXT_LINK    "external link"
#define USER_LINK   "user-defined link"
#define EXT_STORAGE "external storage"
#define VIRTUAL     "virtual dataset"


/* --- WHAT WAS REFUSED --- */

static struct { const char *type; char *name, *file, *object; } refused = { NULL, NULL, NULL, NULL };

static char *copy_string(const char *s) {
  if (!s) return NULL;
  size_t n = strlen(s) + 1;
  char  *x = (char *)malloc(n);
  if (x) memcpy(x, s, n);
  return x;
}

void forget_refusal(void) {
  free(refused.name); free(refused.file); free(refused.object);
  refused.type = NULL;
  refused.name = refused.file = refused.object = NULL;
}

static void record_refusal(const char *name, const char *type, const char *file, const char *object) {
  char *n = copy_string(name), *f = copy_string(file), *o = copy_string(object);
  forget_refusal();
  refused.type = type;
  refused.name = n; refused.file = f; refused.object = o;
}

/* Writes "<external link: file, object>" for what was refused, and forgets it.
 * "<Error>" if that isn't why something failed. */
void describe_refusal(char *out, size_t size) {
  if (!refused.type) { snprintf(out, size, "<Error>"); return; }
  int n = snprintf(out, size, "<%s%s%s%s%s>", refused.type,
                   refused.file   ? ": " : "", refused.file   ? refused.file   : "",
                   refused.object ? ", " : "", refused.object ? refused.object : "");
  if (n >= (int)size) memcpy(out + size - 5, "...>", 5);
  forget_refusal();
}

static SEXP string_or_na(const char *s) { return s ? mkCharCE(s, CE_UTF8) : NA_STRING; }

/* c(name, type, file, object) of what the last call refused, or NULL. */
SEXP C_h5_refused(void) {
  if (!refused.type) return R_NilValue;
  SEXP res = PROTECT(allocVector(STRSXP, 4));
  SET_STRING_ELT(res, 0, string_or_na(refused.name));
  SET_STRING_ELT(res, 1, mkChar(refused.type));
  SET_STRING_ELT(res, 2, string_or_na(refused.file));
  SET_STRING_ELT(res, 3, string_or_na(refused.object));
  forget_refusal();
  UNPROTECT(1);
  return res;
}


/* --- SETTINGS --- */

static int option_is_true(const char *name) {
  SEXP x = GetOption1(install(name));
  return TYPEOF(x) == LGLSXP && XLENGTH(x) == 1 && LOGICAL(x)[0] == TRUE;
}

/* HDF5 runs this before it opens the file that an external link names. */
static herr_t elink_cb(const char *parent_file, const char *parent_group, const char *file,
                       const char *object, unsigned *flags, hid_t fapl_id, void *op_data) {
  if (follow) return 0;
  if (!refused.type) record_refusal(parent_group, EXT_LINK, file, object);
  return -1;
}

/*
 * Lets HDF5 load filters, connectors and drivers from HDF5_PLUGIN_PATH (or its
 * default directory), or stops it. A dataset with a filter HDF5 doesn't have
 * makes it load every library there to look for one, and so does any file that
 * isn't HDF5. The latter ignores H5PLset_loading_state(), hence the paths.
 */
static void allow_plugins(int allow) {
  static int      allowed = 1;
  static char   **paths   = NULL;
  static unsigned n_paths = 0;

  if (allow == allowed) return;
  allowed = allow;

  if (allow) {
    H5PLset_loading_state(H5PL_ALL_PLUGIN);
    for (unsigned i = 0; i < n_paths; i++) {
      if (paths[i]) H5PLappend(paths[i]);
      free(paths[i]);
    }
    free(paths);
    paths   = NULL;
    n_paths = 0;
    return;
  }

  H5PLset_loading_state(0);
  unsigned n = 0;
  if (H5PLsize(&n) < 0 || n == 0) return;
  paths = (char **)calloc(n, sizeof(char *));
  if (paths) n_paths = n;
  for (unsigned i = 0; i < n; i++) {
    ssize_t len = H5PLget(0, NULL, 0);
    if (paths && len >= 0) {
      paths[i] = (char *)malloc((size_t)len + 1);
      if (paths[i]) H5PLget(0, paths[i], (size_t)len + 1);
    }
    H5PLremove(0);
  }
}

static void read_options(void) {
  follow = option_is_true("h5lite.external");
  allow_plugins(option_is_true("h5lite.plugins"));
}

/* Called once, as the package is loaded and before any filter is registered. */
void init_access(void) {
  read_options();

  /* One plain file, whatever HDF5_DRIVER and HDF5_VOL_CONNECTOR say */
  h5_fapl = H5Pcreate(H5P_FILE_ACCESS);
  H5Pset_fapl_sec2(h5_fapl);
  H5Pset_vol(h5_fapl, H5VL_NATIVE, NULL);

  h5_lapl = H5Pcreate(H5P_LINK_ACCESS);
  h5_dapl = H5Pcreate(H5P_DATASET_ACCESS);
  h5_gapl = H5Pcreate(H5P_GROUP_ACCESS);
  if (h5_fapl < 0 || H5Pset_elink_cb(h5_lapl, elink_cb, NULL) < 0 ||
      H5Pset_elink_cb(h5_dapl, elink_cb, NULL) < 0 || H5Pset_elink_cb(h5_gapl, elink_cb, NULL) < 0)
    error("Failed to set up HDF5's access property lists"); // # nocov
}


/* --- FILES --- */

/* Every call into h5lite starts here, or with create_file(). */
hid_t open_file(const char *fname, unsigned flags) {
  read_options();
  forget_refusal();
  return H5Fopen(fname, flags, h5_fapl);
}

hid_t create_file(const char *fname, hid_t fcpl_id) {
  read_options();
  forget_refusal();
  return H5Fcreate(fname, H5F_ACC_EXCL, fcpl_id, h5_fapl);
}

int is_hdf5_file(const char *fname) {
  read_options();
  htri_t is_hdf5 = -1;
  H5E_BEGIN_TRY { is_hdf5 = H5Fis_accessible(fname, h5_fapl); } H5E_END_TRY;
  return is_hdf5 > 0;
}


/* --- NAMES --- */

/* "<group>/<name>". The caller frees it. */
static char *link_path(hid_t group_id, const char *name) {
  ssize_t len = H5Iget_name(group_id, NULL, 0);
  if (len < 0) len = 0;
  size_t size = (size_t)len + strlen(name) + 2;
  char  *path = (char *)malloc(size);
  if (!path) return NULL;
  path[0] = '\0';
  if (len > 0) H5Iget_name(group_id, path, (size_t)len + 1);
  size_t n = strlen(path);
  if (n == 0 || path[n - 1] != '/') path[n++] = '/';
  strcpy(path + n, name);
  return path;
}

/* The file and object that the external link `name` leads to, for the caller to
 * free. Both are NULL if they can't be told. */
static void link_target(hid_t group_id, const char *name, size_t size, char **file, char **object) {
  const char *f = NULL, *o = NULL;
  *file = *object = NULL;
  void *val = malloc(size ? size : 1);
  if (val && H5Lget_val(group_id, name, val, size, h5_lapl) >= 0 &&
      H5Lunpack_elink_val(val, size, NULL, &f, &o) >= 0) {
    *file   = copy_string(f);
    *object = copy_string(o);
  }
  free(val);
}

#define PATH_REFUSED 0
#define PATH_OK      1
#define PATH_MISSING 2
#define PATH_UNKNOWN 3 /* Can't be resolved, though there may be something */
#define MAX_SOFT_LINKS 16 /* HDF5's own limit per name */

/*
 * Resolves `path`, relative to `loc_id`, without leaving the file.
 *
 * @param last   Whether to resolve the last component if that is a link, or
 *               only the groups above it.
 * @param n_soft How many more soft links may be followed.
 * @param group  If not NULL, where to put the group at `path`, opened.
 */
static int resolve(hid_t loc_id, const char *path, int last, int *n_soft, hid_t *group) {

  hid_t cur = H5Gopen2(loc_id, path[0] == '/' ? "/" : ".", h5_gapl);
  if (cur < 0) return PATH_UNKNOWN;

  char *part = (char *)malloc(strlen(path) + 1);
  int   res  = part ? PATH_OK : PATH_UNKNOWN;

  while (res == PATH_OK) {

    /* The next component, skipping what HDF5 skips */
    while (*path == '/') path++;
    if (*path == '\0') break;
    size_t len = strcspn(path, "/");
    memcpy(part, path, len);
    part[len] = '\0';
    path += len;
    if (strcmp(part, ".") == 0) continue;

    const char *rest = path;
    while (*rest == '/') rest++;
    int is_last = (*rest == '\0');

    H5L_info_t info;
    if (H5Lget_info(cur, part, &info, h5_lapl) < 0) {
      res = (H5Lexists(cur, part, h5_lapl) == 0) ? PATH_MISSING : PATH_UNKNOWN;
      break;
    }
    if (is_last && !last) break;

    hid_t next      = -1;
    int   open_next = !is_last || group != NULL;

    if (info.type == H5L_TYPE_HARD) {
      if (open_next && (next = H5Gopen2(cur, part, h5_gapl)) < 0) res = PATH_UNKNOWN;
    }
    else if (info.type == H5L_TYPE_SOFT) {
      size_t size = info.u.val_size;
      char  *to   = (char *)malloc(size + 1);
      if (!to || --*n_soft < 0 || H5Lget_val(cur, part, to, size, h5_lapl) < 0) { res = PATH_UNKNOWN; }
      else {
        to[size] = '\0';
        res = resolve(cur, to, 1, n_soft, open_next ? &next : NULL);
      }
      free(to);
    }
    else {
      char *name = link_path(cur, part), *file = NULL, *object = NULL;
      if (info.type == H5L_TYPE_EXTERNAL) link_target(cur, part, info.u.val_size, &file, &object);
      record_refusal(name, info.type == H5L_TYPE_EXTERNAL ? EXT_LINK : USER_LINK, file, object);
      free(name); free(file); free(object);
      res = PATH_REFUSED;
    }

    if (next >= 0) { H5Gclose(cur); cur = next; }
  }

  free(part);
  if (res == PATH_OK && group) { *group = cur; }
  else                         { H5Gclose(cur); }
  return res;
}

/*
 * May HDF5 be given `path`? Returns 0, having recorded why, if getting there
 * takes an external or user-defined link. With `last` 0, `path` may itself be
 * one, for calls that only deal with the link. A path that doesn't exist or
 * can't be resolved is fine: HDF5 won't get there either.
 */
int check_path(hid_t loc_id, const char *path, int last) {
  if (follow) return 1;
  int res = PATH_REFUSED, n_soft = MAX_SOFT_LINKS;
  H5E_BEGIN_TRY { res = resolve(loc_id, path, last, &n_soft, NULL); } H5E_END_TRY;
  return res != PATH_REFUSED;
}

hid_t open_object(hid_t loc_id, const char *path) {
  if (!check_path(loc_id, path, 1)) return -1;
  return H5Oopen(loc_id, path, h5_lapl);
}

hid_t open_attribute(hid_t loc_id, const char *path, const char *attr) {
  if (!check_path(loc_id, path, 1)) return -1;
  return H5Aopen_by_name(loc_id, path, attr, H5P_DEFAULT, h5_lapl);
}


/* --- DATASETS --- */

/* Called with each other place a dataset's values are in. Non-zero to stop. */
typedef int (*place_fn)(const char *type, const char *file, const char *object, void *op_data);

/*
 * A virtual dataset's source in its own file, "." is as safe as what it names:
 * an ordinary dataset, which has its values here, or none, for fill values.
 * "%" may stand for a number, so there it isn't known which datasets it names.
 */
static int is_safe_source(hid_t file_id, const char *file, const char *object) {
  if (strcmp(file, ".") != 0 || strchr(object, '%')) return 0;

  int n_soft = MAX_SOFT_LINKS;
  int res    = resolve(file_id, object, 1, &n_soft, NULL);
  if (res == PATH_REFUSED) { forget_refusal(); return 0; }
  if (res == PATH_MISSING) return 1;
  if (res != PATH_OK)      return 0;

  int   safe    = 0;
  hid_t dset_id = H5Dopen2(file_id, object, h5_dapl);
  if (dset_id < 0) return 0;
  hid_t dcpl_id = H5Dget_create_plist(dset_id);
  if (dcpl_id >= 0) {
    H5D_layout_t layout = H5Pget_layout(dcpl_id);
    safe = layout >= 0 && layout != H5D_VIRTUAL && H5Pget_external_count(dcpl_id) == 0;
    H5Pclose(dcpl_id);
  }
  H5Dclose(dset_id);
  return safe;
}

/* The name of an external file of a dataset. The caller frees it. */
static char *external_name(hid_t dcpl_id, unsigned i) {
  for (size_t size = 256; ; size *= 4) { /* HDF5 has no way to ask how long it is */
    char *name = (char *)calloc(size, 1);
    if (!name) return NULL;
    if (H5Pget_external(dcpl_id, i, size - 1, name, NULL, NULL) < 0) { free(name); return NULL; }
    if (strlen(name) < size - 1) return name;
    free(name);
  }
}

/* The file, or dataset, of a virtual dataset's source. The caller frees it. */
static char *source_name(ssize_t (*get)(hid_t, size_t, char *, size_t), hid_t dcpl_id, size_t i) {
  ssize_t len  = get(dcpl_id, i, NULL, 0);
  char   *name = (len < 0) ? NULL : (char *)calloc((size_t)len + 1, 1);
  if (name && get(dcpl_id, i, name, (size_t)len + 1) < 0) { free(name); return NULL; }
  return name;
}

/*
 * Finds the places outside of its file that a dataset takes its values from.
 * None of the calls here opens them.
 * @return How many `fn` was told of, or -1 if they can't be told.
 */
static int dataset_places(hid_t dset_id, place_fn fn, void *op_data) {
  int   n       = 0;
  int   stop    = 0;
  hid_t dcpl_id = H5Dget_create_plist(dset_id);
  if (dcpl_id < 0) return -1;

  int n_ext = H5Pget_external_count(dcpl_id);
  if (n_ext < 0) n = -1;
  for (int i = 0; i < n_ext && !stop; i++) {
    char *file = external_name(dcpl_id, (unsigned)i);
    stop = fn(EXT_STORAGE, file, NULL, op_data);
    free(file);
    n++;
  }

  H5D_layout_t layout = H5Pget_layout(dcpl_id);
  if (layout < 0) n = -1;
  if (layout == H5D_VIRTUAL && n >= 0) {
    size_t n_src   = 0;
    hid_t  file_id = H5Iget_file_id(dset_id);
    if (file_id < 0 || H5Pget_virtual_count(dcpl_id, &n_src) < 0) n = -1;

    char *last_file = NULL, *last_object = NULL; /* Often the same many times */
    for (size_t i = 0; i < n_src && n >= 0 && !stop; i++) {
      char *file   = source_name(H5Pget_virtual_filename, dcpl_id, i);
      char *object = source_name(H5Pget_virtual_dsetname, dcpl_id, i);
      if (!file || !object) { n = -1; }
      else if (last_file && strcmp(file, last_file) == 0 && strcmp(object, last_object) == 0) {}
      else if (!is_safe_source(file_id, file, object)) {
        stop = fn(VIRTUAL, file, object, op_data);
        n++;
      }
      free(last_file); free(last_object);
      last_file = file; last_object = object;
      if (n < 0) break;
    }
    free(last_file); free(last_object);
    if (file_id >= 0) H5Fclose(file_id);
  }

  H5Pclose(dcpl_id);
  return n;
}

int is_virtual(hid_t dset_id) {
  hid_t dcpl_id = H5Dget_create_plist(dset_id);
  int   res     = (dcpl_id < 0) || H5Pget_layout(dcpl_id) == H5D_VIRTUAL;
  if (dcpl_id >= 0) H5Pclose(dcpl_id);
  return res;
}

typedef struct { const char *name; int need; int refused; } check_t;

static int refuse_place(const char *type, const char *file, const char *object, void *op_data) {
  check_t *check = (check_t *)op_data;
  /* The extent of a dataset with external storage is in this file */
  if (check->need == NEED_EXTENT && strcmp(type, EXT_STORAGE) == 0) return 0;
  record_refusal(check->name, type, file, object);
  check->refused = 1;
  return 1;
}

/*
 * May HDF5 be asked for the extent (NEED_EXTENT) or values (NEED_VALUES) of a
 * dataset? Returns 0 if they are in another file, having recorded that, or if
 * that can't be told.
 */
int check_dataset(hid_t dset_id, const char *name, int need) {
  if (follow) return 1;
  check_t check = { name, need, 0 };
  int     n     = -1;
  H5E_BEGIN_TRY { n = dataset_places(dset_id, refuse_place, &check); } H5E_END_TRY;
  return n >= 0 && !check.refused;
}

/* Opens the dataset at `path`, if what is needed of it is in this file. */
hid_t open_dataset(hid_t loc_id, const char *path, int need) {
  if (!check_path(loc_id, path, 1)) return -1;
  hid_t dset_id = H5Dopen2(loc_id, path, h5_dapl);
  if (dset_id >= 0 && need != NEED_NOTHING && !check_dataset(dset_id, path, need)) {
    H5Dclose(dset_id);
    return -1;
  }
  return dset_id;
}


/* --- WALKING A FILE --- */

/*
 * h5lite walks files itself. H5Ovisit() calls itself for each group within a
 * group, so a small file with enough of them overflows the C stack.
 *
 * What a walk allocates is freed by the next one, or by C_h5_close_all() after
 * an R error, so that callbacks may raise one.
 */

static link_list_t links = { NULL, 0, 0 };

static void free_links(link_list_t *list) {
  for (size_t i = 0; i < list->n; i++) {
    free(list->x[i].name); free(list->x[i].file); free(list->x[i].object);
  }
  free(list->x);
  list->x = NULL;
  list->n = list->cap = 0;
}

static struct { size_t *stack; size_t n, cap; H5O_token_t *seen; char *used; size_t n_seen, n_slots; }
  walk = { NULL, 0, 0, NULL, NULL, 0, 0 };

void free_walk(void) {
  free_links(&links);
  free(walk.stack); free(walk.seen); free(walk.used);
  memset(&walk, 0, sizeof(walk));
}

/* Adds an object to those seen: 1 if it is new, 0 if not, -1 without memory. */
static int see(const H5O_token_t *token) {
  if (walk.n_seen * 2 >= walk.n_slots) {
    size_t       n    = walk.n_slots ? walk.n_slots * 2 : 256;
    H5O_token_t *seen = (H5O_token_t *)malloc(n * sizeof(H5O_token_t));
    char        *used = (char *)calloc(n, 1);
    if (!seen || !used) { free(seen); free(used); return -1; } // # nocov
    H5O_token_t *old_seen = walk.seen;
    char        *old_used = walk.used;
    size_t       n_old    = walk.n_slots;
    walk.seen = seen; walk.used = used; walk.n_slots = n; walk.n_seen = 0;
    for (size_t i = 0; i < n_old; i++) if (old_used[i]) see(&old_seen[i]);
    free(old_seen); free(old_used);
  }
  uint64_t hash = 14695981039346656037ULL; /* FNV-1a */
  for (size_t i = 0; i < sizeof(token->__data); i++) hash = (hash ^ token->__data[i]) * 1099511628211ULL;
  hash ^= hash >> 32;
  size_t slot = (size_t)(hash % walk.n_slots);
  while (walk.used[slot]) {
    if (memcmp(&walk.seen[slot], token, sizeof(*token)) == 0) return 0;
    slot = (slot + 1) % walk.n_slots;
  }
  walk.used[slot] = 1;
  walk.seen[slot] = *token;
  walk.n_seen++;
  return 1;
}

typedef struct { link_list_t *list; size_t parent; } add_link_t;

/* H5Literate callback: adds one link to the list. */
static herr_t add_link(hid_t group_id, const char *name, const H5L_info_t *info, void *op_data) {
  add_link_t  *add  = (add_link_t *)op_data;
  link_list_t *list = add->list;

  if (list->n == list->cap) {
    size_t  cap  = list->cap ? list->cap * 2 : 64;
    link_t *grow = (link_t *)realloc(list->x, cap * sizeof(link_t));
    if (!grow) return -1; // # nocov
    list->x   = grow;
    list->cap = cap;
  }

  link_t link;
  memset(&link, 0, sizeof(link));
  link.name   = copy_string(name);
  link.parent = add->parent;
  link.type   = info->type;
  if (!link.name) return -1; // # nocov

  if (info->type == H5L_TYPE_HARD) { link.token = info->u.token; }
  /* A link that isn't what its name leads to can't be reached by h5lite */
  else if (info->type == H5L_TYPE_EXTERNAL && !strchr(name, '/') && strcmp(name, ".") != 0)
    link_target(group_id, name, info->u.val_size, &link.file, &link.object);

  list->x[list->n++] = link;
  return 0;
}

/* Adds the links in a group to `list`, in the order of `idx`. */
static herr_t add_links(hid_t group_id, H5_index_t idx, link_list_t *list, size_t parent) {
  add_link_t add = { list, parent };
  return H5Literate(group_id, idx, H5_ITER_INC, NULL, add_link, &add);
}

/* Lists the links in a group. By name, if not by the index asked for. */
herr_t list_links(hid_t group_id, H5_index_t idx, link_list_t *list) {
  herr_t status = -1;
  H5E_BEGIN_TRY {
    status = add_links(group_id, idx, list, 0);
    if (status < 0 && idx != H5_INDEX_NAME) {
      free_links(list);
      status = add_links(group_id, H5_INDEX_NAME, list, 0);
    }
  } H5E_END_TRY;
  return status;
}

void close_links(link_list_t *list) { free_links(list); }

static void check_interrupt(void *x) { R_CheckUserInterrupt(); }

/*
 * Calls `fn` with everything below `obj_id`, as H5Ovisit() would: each group's
 * contents by name, and each object once, by the first path it is found at. It
 * is also told of the links that aren't hard ones, and of objects that can't be
 * opened, with an `obj_id` below zero. No link is followed.
 *
 * @return 0, -1 if part of the file couldn't be examined, or what `fn` returned
 *         to stop.
 */
int walk_file(hid_t obj_id, walk_fn fn, void *op_data) {
  free_walk();

  H5O_info_t info;
  if (H5Oget_info(obj_id, &info, H5O_INFO_BASIC) < 0) return -1;
  if (info.type != H5O_TYPE_GROUP) return 0;
  if (see(&info.token) < 0) return -1; // # nocov

  int    res    = 0;
  size_t parent = NO_PARENT;
  hid_t  cur    = obj_id;

  for (size_t count = 1; ; count++) {

    /* Go into the group, leaving its first link on top of the stack */
    if (cur >= 0) {
      size_t from = links.n;
      if (add_links(cur, H5_INDEX_NAME, &links, parent) < 0) res = -1;
      if (cur != obj_id) H5Oclose(cur);
      cur = -1;
      size_t need = walk.n + (links.n - from);
      if (need > walk.cap) {
        size_t *grow = (size_t *)realloc(walk.stack, need * 2 * sizeof(size_t));
        if (!grow) return -1; // # nocov
        walk.stack = grow;
        walk.cap   = need * 2;
      }
      for (size_t i = links.n; i > from; i--) walk.stack[walk.n++] = i - 1;
    }

    if (walk.n == 0) return res;
    if (count % 1024 == 0 && !R_ToplevelExec(check_interrupt, NULL)) error("Interrupted"); // # nocov

    size_t i  = walk.stack[--walk.n];
    hid_t  id = -1;
    if (links.x[i].type == H5L_TYPE_HARD) {
      int is_new = see(&links.x[i].token);
      if (is_new < 0)  return -1; // # nocov
      if (is_new == 0) continue;
      id = H5Oopen_by_token(obj_id, links.x[i].token);
      if (id < 0) res = -1;
    }

    int stop = fn(id, i, op_data);
    if      (id >= 0 && !stop && H5Iget_type(id) == H5I_GROUP) { cur = id; parent = i; }
    else if (id >= 0)                                          { H5Oclose(id); }
    if (stop) return stop;
  }
}

const link_t *walked_link(size_t i) { return &links.x[i]; }

/* The path of link `i` of the walk, after `prefix` and a "/" if that isn't
 * NULL. The caller frees it. */
char *walked_path(size_t i, const char *prefix) {
  size_t len = 0;
  for (size_t j = i; j != NO_PARENT; j = links.x[j].parent) len += strlen(links.x[j].name) + 1;
  size_t n_prefix = prefix ? strlen(prefix) + 1 : 0;

  char *path = (char *)malloc(n_prefix + len);
  if (!path) return NULL; // # nocov
  char *at = path + n_prefix + len;
  for (size_t j = i; j != NO_PARENT; j = links.x[j].parent) {
    size_t n = strlen(links.x[j].name);
    *--at = (j == i) ? '\0' : '/';
    at -= n;
    memcpy(at, links.x[j].name, n);
  }
  if (prefix) { memcpy(path, prefix, n_prefix - 1); path[n_prefix - 1] = '/'; }
  return path;
}


/* --- REPORT --- */

typedef struct { char *name; const char *type; char *file, *object; } place_t;

/* Freed by the next report or, after an R error, by C_h5_close_all() */
static struct { place_t *x; size_t n, cap, bytes; } places = { NULL, 0, 0, 0 };

void free_places(void) {
  for (size_t i = 0; i < places.n; i++) { free(places.x[i].name); free(places.x[i].file); free(places.x[i].object); }
  free(places.x);
  memset(&places, 0, sizeof(places));
}

static size_t length_of(const char *s) { return s ? strlen(s) : 0; }

/* -2 if the report would be out of all proportion to the file. */
static int add_place(const char *name, const char *type, const char *file, const char *object) {
  places.bytes += length_of(name) + length_of(file) + length_of(object);
  if (places.bytes > MAX_NAME_BYTES) return -2;
  if (places.n == places.cap) {
    size_t   cap  = places.cap ? places.cap * 2 : 16;
    place_t *grow = (place_t *)realloc(places.x, cap * sizeof(place_t));
    if (!grow) return -2; // # nocov
    places.x   = grow;
    places.cap = cap;
  }
  place_t place = { copy_string(name), type, copy_string(file), copy_string(object) };
  places.x[places.n++] = place;
  return 0;
}

typedef struct { const char *name; int status; } report_t;

static int report_place(const char *type, const char *file, const char *object, void *op_data) {
  report_t *report = (report_t *)op_data;
  report->status = add_place(report->name, type, file, object);
  return report->status;
}

/* Reports on a dataset, and on the labels it has: h5_read() reads those too,
 * by reference, so they may be a dataset that has no name of its own. */
static int report_dataset(hid_t dset_id, const char *name) {
  report_t report = { name, 0 };
  if (dataset_places(dset_id, report_place, &report) < 0 && report.status == 0) return -1;

  int rank = scale_rank(dset_id);
  for (int d = 0; d < rank && report.status == 0; d++) {
    hid_t scale_id;
    if (open_scales(dset_id, d, &scale_id, 1) == 0) continue;
    int n = dataset_places(scale_id, report_place, &report);
    H5Dclose(scale_id);
    if (n < 0 && report.status == 0) return -1;
  }
  return report.status;
}

static int report_object(hid_t obj_id, size_t i, void *op_data) {
  const link_t *link = walked_link(i);
  if (link->type == H5L_TYPE_SOFT) return 0;
  if (link->type == H5L_TYPE_HARD && obj_id < 0) return -1;
  if (link->type == H5L_TYPE_HARD && H5Iget_type(obj_id) != H5I_DATASET) return 0;

  char *name = walked_path(i, (const char *)op_data);
  if (!name) return -2; // # nocov
  int res;
  if      (link->type == H5L_TYPE_HARD)     res = report_dataset(obj_id, name);
  else if (link->type == H5L_TYPE_EXTERNAL) res = add_place(name, EXT_LINK, link->file, link->object);
  else                                      res = add_place(name, USER_LINK, NULL, NULL);
  free(name);
  return res;
}

/*
 * C implementation of h5_external(): list(name, type, file, object) of all that
 * the object at `obj_name`, and what is in it, refers to outside of the file.
 * `obj_name` must be an absolute path.
 */
SEXP C_h5_external(SEXP filename, SEXP obj_name) {
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(obj_name, 0));

  free_places();
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  follow = 0; /* Never here, whatever the option */

  int res = 0;
  H5E_BEGIN_TRY {
    if (!check_path(file_id, oname, 1)) {
      res = add_place(refused.name, refused.type, refused.file, refused.object);
      forget_refusal();
    }
    else {
      hid_t obj_id = H5Oopen(file_id, oname, h5_lapl);
      if      (obj_id < 0)                         res = -1;
      else if (H5Iget_type(obj_id) == H5I_DATASET) res = report_dataset(obj_id, oname);
      else    res = walk_file(obj_id, report_object, (void *)(strcmp(oname, "/") == 0 ? "" : oname));
      if (obj_id >= 0) H5Oclose(obj_id);
    }
  } H5E_END_TRY;

  free_walk();
  H5Fclose(file_id);
  /* Not the same as none: what couldn't be examined may refer to anything */
  if (res == -1) error("Failed to examine all of '%s' in file: %s", oname, fname);
  if (res != 0)  error("'%s' refers to other files too many times to list: %s", oname, fname);

  R_xlen_t n = (R_xlen_t)places.n;
  SEXP out = PROTECT(allocVector(VECSXP, 4));
  for (int j = 0; j < 4; j++) SET_VECTOR_ELT(out, j, allocVector(STRSXP, n));
  for (R_xlen_t i = 0; i < n; i++) {
    SET_STRING_ELT(VECTOR_ELT(out, 0), i, string_or_na(places.x[i].name));
    SET_STRING_ELT(VECTOR_ELT(out, 1), i, mkChar(places.x[i].type));
    SET_STRING_ELT(VECTOR_ELT(out, 2), i, string_or_na(places.x[i].file));
    SET_STRING_ELT(VECTOR_ELT(out, 3), i, string_or_na(places.x[i].object));
  }
  free_places();
  UNPROTECT(1);
  return out;
}
