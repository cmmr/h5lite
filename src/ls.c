#include "h5lite.h"

/* --- FORMATTING HELPERS --- */

/*
 * Constructs the type string based on HDF5 type and dataspace.
 * Format examples:
 * "<float64 scalar>"   (Scalar)
 * "<int32 x 10>"       (1D Array)
 * "<double x 10 x 5>"  (2D Array)
 * * @param obj_id   ID of the object (Dataset or Attribute)
 * @param type_id  ID of the datatype (caller must open/get this)
 * @param space_id ID of the dataspace (caller must open/get this)
 * @param buffer   Buffer to write the string into
 * @param buf_len  Size of buffer
 */
static void format_type_and_dims(hid_t type_id, hid_t space_id, char *buffer, size_t buf_len) {
  /* Ensure buffer starts empty */
  if (buf_len <= 0) return;
  buffer[0] = '\0';
  
  /* 1. Get Type Name (e.g., "int32") */
  SEXP type_sexp = h5_type_to_rstr(type_id);
  PROTECT(type_sexp); 
  const char *type_base = CHAR(STRING_ELT(type_sexp, 0));
  
  /* 2. Get Dimensions */
  int ndims = H5Sget_simple_extent_ndims(space_id);
  
  if (ndims == 0) {
    /* Scalar Case: "<type scalar>" */
    snprintf(buffer, buf_len, "<%s scalar>", type_base);
  } else {
    /* Array Case: "<type x dim1 x ...>" */
    snprintf(buffer, buf_len, "<%s", type_base);
    
    hsize_t *dims = (hsize_t *)R_alloc(ndims, sizeof(hsize_t));
    H5Sget_simple_extent_dims(space_id, dims, NULL);
    
    char tmp[64];
    for(int i = 0; i < ndims; i++) {
      /* \xC3\x97 = × */
      snprintf(tmp, sizeof(tmp), " \xC3\x97 %llu", (unsigned long long)dims[i]);
      
      /* Safe concatenation: ensure we don't write past buf_len */
      size_t current_len = strlen(buffer);
      if (current_len < buf_len - 1) {
        strncat(buffer, tmp, buf_len - current_len - 1);
      }
    }
    
    /* Close string: ">" */
    size_t current_len = strlen(buffer);
    if (current_len < buf_len - 1) {
      strncat(buffer, ">", buf_len - current_len - 1);
    } else { // # nocov start
      buffer[buf_len - 2] = '>'; 
      buffer[buf_len - 1] = '\0'; 
    } // # nocov end
  }
  
  UNPROTECT(1); // type_sexp
}

/*
 * Helper to format the type of a compound member. 
 * Since members don't have dataspaces (unless they are arrays), 
 * we inspect the type class directly.
 */
static void format_member_type(hid_t type_id, char *buffer, size_t buf_len) {
  if (buf_len == 0) return;
  buffer[0] = '\0';

  SEXP type_sexp = h5_type_to_rstr(type_id);
  PROTECT(type_sexp); 
  const char *type_base = CHAR(STRING_ELT(type_sexp, 0));

  H5T_class_t tclass = H5Tget_class(type_id);
  
  if (tclass == H5T_ARRAY) { // # nocov start
    /* Array member */
    int ndims = H5Tget_array_ndims(type_id);
    hsize_t dims[32];
    H5Tget_array_dims2(type_id, dims);
    
    snprintf(buffer, buf_len, "<%s", type_base);
    char tmp[64];
    for(int i=0; i<ndims; i++) {
       snprintf(tmp, sizeof(tmp), " \xC3\x97 %llu", (unsigned long long)dims[i]);
       strncat(buffer, tmp, buf_len - strlen(buffer) - 1);
    }
    strncat(buffer, ">", buf_len - strlen(buffer) - 1);

  } // # nocov end
  else {
    /* Non-array member: Just print the type (e.g. "<uint8>" or "<utf8[3]>") */
    snprintf(buffer, buf_len, "<%s>", type_base);
  }

  UNPROTECT(1); // type_sexp
}

/* --- ORDERING HELPERS --- */

/* The index to list a group's links by: creation order if the group tracks it. */
H5_index_t link_index(hid_t group_id) {
  unsigned flags = 0;
  H5E_BEGIN_TRY {
    hid_t gcpl_id = H5Gget_create_plist(group_id);
    if (gcpl_id >= 0) { H5Pget_link_creation_order(gcpl_id, &flags); H5Pclose(gcpl_id); }
  } H5E_END_TRY;
  return (flags & H5P_CRT_ORDER_INDEXED) ? H5_INDEX_CRT_ORDER : H5_INDEX_NAME;
}

/* The index to list an object's attributes by: creation order if it tracks it. */
H5_index_t attr_index(hid_t obj_id) {
  unsigned flags = 0;
  H5E_BEGIN_TRY {
    hid_t ocpl_id = -1;
    H5I_type_t type = H5Iget_type(obj_id);
    if      (type == H5I_DATASET)  ocpl_id = H5Dget_create_plist(obj_id);
    else if (type == H5I_GROUP)    ocpl_id = H5Gget_create_plist(obj_id);
    else if (type == H5I_DATATYPE) ocpl_id = H5Tget_create_plist(obj_id);
    if (ocpl_id >= 0) { H5Pget_attr_creation_order(ocpl_id, &flags); H5Pclose(ocpl_id); }
  } H5E_END_TRY;
  return (flags & H5P_CRT_ORDER_INDEXED) ? H5_INDEX_CRT_ORDER : H5_INDEX_NAME;
}

/* The name of the i-th attribute of `obj_id`, or NULL. The caller frees it. */
static char *attr_name_by_idx(hid_t obj_id, H5_index_t idx, hsize_t i) {
  ssize_t len = H5Aget_name_by_idx(obj_id, ".", idx, H5_ITER_INC, i, NULL, 0, H5P_DEFAULT);
  if (len < 0) return NULL;
  char *name = (char *)malloc((size_t)len + 1);
  if (name) H5Aget_name_by_idx(obj_id, ".", idx, H5_ITER_INC, i, name, (size_t)len + 1, H5P_DEFAULT);
  return name;
}

/* Attributes HDF5 uses to link dimension scales, which h5lite doesn't show. */
static int is_hidden_attr(const char *name) {
  return strcmp(name, "DIMENSION_LIST") == 0 || strcmp(name, "REFERENCE_LIST") == 0;
}


/* Names are the file's: keep them from moving the cursor or breaking the line. */
static const char *printable(char *name) {
  if (!name) return "?"; // # nocov
  for (char *c = name; *c; c++)
    if ((unsigned char)*c < 0x20 || *c == 0x7F) *c = '?';
  return name;
}


/* --- RECURSIVE PRINTING LOGIC --- */

/* The groups being printed, to notice one that is inside itself. */
typedef struct parent_t {
  const struct parent_t *up;
  unsigned long          fileno;
  H5O_token_t            token;
} parent_t;

static int is_parent(const parent_t *p, const H5O_info_t *info) {
  for (; p; p = p->up)
    if (p->fileno == info->fileno && memcmp(&p->token, &info->token, sizeof(p->token)) == 0) return 1;
  return 0;
}

/* Prints one member of a group that isn't there to be opened. */
static void print_link(const char *prefix, const char *connector, const char *name,
                       const char *col, const char *what, const char *reset) {
  Rprintf("%s%s %s %s%s%s\n", prefix, connector, name, col, what, reset);
}

/*
 * Recursively lists contents of a group/object with UTF-8 tree formatting.
 * * @param loc_id The ID of the current group being scanned.
 * @param prefix The current ASCII prefix string.
 * @param show_attrs Boolean (1 or 0) indicating whether to list attributes.
 * @param show_members Boolean (1 or 0) indicating whether to list compound members.
 * @param up The groups that this one is in.
 */
static void h5_list_recursive(hid_t loc_id, const char *prefix, int show_attrs, int show_members, int show_markup, const parent_t *up) {
  
  /* A file can have groups nested deeper than C can recurse */
  R_CheckStack();
  R_CheckUserInterrupt();
  
  /* --- COLOR & FORMATTING DEFINITIONS --- */
  
  /* ANSI Color Codes
   * \033[90m = Bright Black (Dark Grey) - nice for "subtle" info
   * \033[3m  = Italic
   * \033[0m  = Reset to default
   */
  const char *col_subtle = show_markup ? "\033[90m" : "";
  const char *col_italic = show_markup ? "\033[3m"  : "";
  const char *col_reset  = show_markup ? "\033[0m"  : "";
  
  
  unsigned fields = H5O_INFO_BASIC;
  if (show_attrs) fields |= H5O_INFO_NUM_ATTRS;
  
  H5O_info_t oinfo;
  if(H5Oget_info(loc_id, &oinfo, fields) < 0) return;
  parent_t self = { up, oinfo.fileno, oinfo.token };
  
    /* 1. Count Attributes, leaving out HDF5's dimension scale bookkeeping */
  H5_index_t attr_idx  = attr_index(loc_id);
  hsize_t    n_attrs   = 0;
  hsize_t    all_attrs = show_attrs ? oinfo.num_attrs : 0;
  for (hsize_t i = 0; i < all_attrs; i++) {
    char *aname = attr_name_by_idx(loc_id, attr_idx, i);
    if (aname && !is_hidden_attr(aname)) n_attrs++;
    free(aname);
  }

  /* 2. Count Compound Members (if this object is a compound dataset) */
  hsize_t n_members = 0;
  hid_t compound_tid = -1;
  if (oinfo.type == H5O_TYPE_DATASET && show_members) {
    compound_tid = H5Dget_type(loc_id);
    if (H5Tget_class(compound_tid) == H5T_COMPOUND) {
      n_members = H5Tget_nmembers(compound_tid);
    } else {
      H5Tclose(compound_tid);
      compound_tid = -1;
    }
  }
  
  /* 3. List Links (children objects), in creation order where tracked, if this is a group */
  link_list_t links = { NULL, 0, 0 };
  if (oinfo.type == H5O_TYPE_GROUP) list_links(loc_id, link_index(loc_id), &links);
  hsize_t n_links = links.n;
  
  hsize_t total_items = n_attrs + n_members + n_links;
  
  if (total_items == 0) {
    if (compound_tid >= 0) H5Tclose(compound_tid);
    return;
  }
  
  /* Tree Connectors */
  const char *conn_norm = "\xE2\x94\x9C\xE2\x94\x80\xE2\x94\x80";
  const char *conn_last = "\xE2\x94\x94\xE2\x94\x80\xE2\x94\x80";
  const char *pref_norm = "\xE2\x94\x82   ";
  const char *pref_last = "    ";
  
    /* --- PHASE 1: Attributes --- */
  hsize_t n_shown = 0;
  for (hsize_t i = 0; i < all_attrs; i++) {

      /* Get Name */
      char *attr_name = attr_name_by_idx(loc_id, attr_idx, i);
      if (!attr_name || is_hidden_attr(attr_name)) { free(attr_name); continue; }
      int is_last = (n_shown++ == total_items - 1);

      /* Open Attribute */
      hid_t attr_id = H5Aopen_by_idx(loc_id, ".", attr_idx, H5_ITER_INC, i, H5P_DEFAULT, H5P_DEFAULT);
      if (attr_id < 0) { free(attr_name); continue; }
      
      /* Get Type Info */
      hid_t atype  = H5Aget_type(attr_id);
      hid_t aspace = H5Aget_space(attr_id);
      char type_str[256];
      format_type_and_dims(atype, aspace, type_str, sizeof(type_str));
      H5Sclose(aspace);
      
      /* Print: prefix + connector + " " + @ + ITALIC(name) + " " + SUBTLE(type) */
      Rprintf("%s%s @%s%s%s %s%s%s\n", 
              prefix, 
              (is_last ? conn_last : conn_norm), 
              col_italic, printable(attr_name), col_reset, 
              col_subtle, type_str, col_reset);
      
      /* Check for Compound Attribute Members */
      if (show_members && H5Tget_class(atype) == H5T_COMPOUND) {
        int n_memb = H5Tget_nmembers(atype);
        if (n_memb > 0) {
           /* Prepare prefix for the attribute's members.
            * If the attribute itself was last, its children get blank space.
            * Otherwise they get a vertical bar.
            */
           char memb_prefix[1024];
           snprintf(memb_prefix, sizeof(memb_prefix), "%s%s", prefix, (is_last ? pref_last : pref_norm));
           
           for (int m = 0; m < n_memb; m++) {
             int is_last_memb = (m == n_memb - 1);
             char *mname = H5Tget_member_name(atype, (unsigned)m);
             hid_t mtype = H5Tget_member_type(atype, (unsigned)m);
             char mtype_str[256];
             format_member_type(mtype, mtype_str, sizeof(mtype_str));
             
             Rprintf("%s%s $%s%s%s %s%s%s\n", 
                     memb_prefix,
                     (is_last_memb ? conn_last : conn_norm),
                     col_italic, printable(mname), col_reset, 
                     col_subtle, mtype_str, col_reset);
             
             H5free_memory(mname);
             H5Tclose(mtype);
           }
        }
      }

            /* Close attribute type AFTER using it */
      H5Tclose(atype);
      H5Aclose(attr_id);
      free(attr_name);
  }

  /* --- PHASE 2: Compound Members (Datasets) --- */
  if (n_members > 0 && compound_tid >= 0) {
    for (hsize_t i = 0; i < n_members; i++) {
      /* Calculate global index to determine tree structure */
      hsize_t global_idx = n_attrs + i;
      int is_last = (global_idx == total_items - 1);

      char *memb_name = H5Tget_member_name(compound_tid, (unsigned)i);
      hid_t memb_type = H5Tget_member_type(compound_tid, (unsigned)i);
      
      char type_str[256];
      format_member_type(memb_type, type_str, sizeof(type_str));
      
      /* Print: prefix + connector + " " + $ + ITALIC(name) + " " + SUBTLE(type) */
      Rprintf("%s%s $%s%s%s %s%s%s\n", 
              prefix, 
              (is_last ? conn_last : conn_norm), 
              col_italic, printable(memb_name), col_reset, 
              col_subtle, type_str, col_reset);

      H5free_memory(memb_name);
      H5Tclose(memb_type);
    }
    H5Tclose(compound_tid);
  }

  /* --- PHASE 3: Links (Children) --- */
  for (hsize_t i = 0; i < n_links; i++) {
    hsize_t global_idx = n_attrs + n_members + i;
    int is_last = (global_idx == total_items - 1);
    char *name = links.x[i].name;
    const char *conn = is_last ? conn_last : conn_norm;
    
    /* Open Object to inspect type/recurse */
    hid_t oid = open_object(loc_id, name);
    if (oid < 0) {
      char what[512];
      describe_refusal(what, sizeof(what));
      print_link(prefix, conn, printable(name), col_subtle, printable(what), col_reset);
      continue;
    }
    
    /* Determine Object Info */
    H5O_info_t child_info;
    if (H5Oget_info(oid, &child_info, H5O_INFO_BASIC) < 0) { H5Oclose(oid); continue; }
    
    char type_str[256] = ""; 
    int is_group = (child_info.type == H5O_TYPE_GROUP);
    int is_dataset = (child_info.type == H5O_TYPE_DATASET);
    int is_compound_ds = 0;
    
    if (is_group) {
      /* Group: Leave type_str empty */
    } else if (is_dataset) {
      hid_t dtype = H5Dget_type(oid);
      if (H5Tget_class(dtype) == H5T_COMPOUND) is_compound_ds = 1;
      if (check_dataset(oid, name, NEED_EXTENT)) {
        hid_t dspace = H5Dget_space(oid);
        format_type_and_dims(dtype, dspace, type_str, sizeof(type_str));
        H5Sclose(dspace);
      } else {
        describe_refusal(type_str, sizeof(type_str));
      }
      H5Tclose(dtype);
    } else {
      snprintf(type_str, sizeof(type_str), "<NamedType>");  // # nocov
    }
    
    /* Print current node 
     * If Group: Print Name suffixed with /
     * If Dataset: Print Name + Subtle Type Info
     */
    if (is_group) {
      Rprintf("%s%s %s/\n", 
              prefix, (is_last ? conn_last : conn_norm), 
              printable(name));
    } else {
      Rprintf("%s%s %s %s%s%s\n", 
              prefix, (is_last ? conn_last : conn_norm), 
              printable(name), col_subtle, printable(type_str), col_reset);
    }
    
    /* Recurse if Group OR if Compound Dataset (to show members) OR if Attributes requested */
    int should_recurse = is_group || show_attrs || (is_compound_ds && show_members);
    if (is_group && is_parent(&self, &child_info)) should_recurse = 0;
    
    if (should_recurse) {
      /* Create new prefix */
      char new_prefix[1024]; 
      
      /* Safety: Ensure we don't overflow the prefix stack buffer */
      snprintf(new_prefix, sizeof(new_prefix), "%s%s", prefix, (is_last ? pref_last : pref_norm));
      
      h5_list_recursive(oid, new_prefix, show_attrs, show_members, show_markup, &self);
    }

    H5Oclose(oid);
  }
  close_links(&links);
}

/*
 * C implementation of h5_str().
 * Prints a tree-structured recursive summary of an HDF5 object.
 * * @param filename   HDF5 file path
 * @param group_name Root group to start listing from
 * @param attrs      Logical TRUE to list attributes, FALSE to hide them.
 * @param members    Logical TRUE to list compound members, FALSE to hide them.
 */
SEXP C_h5_str(SEXP filename, SEXP group_name, SEXP attrs, SEXP members, SEXP markup) {
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *gname = Rf_translateCharUTF8(STRING_ELT(group_name, 0));
  int show_attrs   = LOGICAL(attrs)[0];
  int show_members = LOGICAL(members)[0];
  int show_markup  = LOGICAL(markup)[0];
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t group_id = open_object(file_id, gname);
  if (group_id < 0) {
    H5Fclose(file_id); 
    error("Failed to open group/object: %s", gname); 
  }
  
  /* Print Header (Directory Style) */
  /* If it's a group, append trailing slash for consistency */
  H5O_info_t root_info;
  H5Oget_info(group_id, &root_info, H5O_INFO_BASIC);
  if (root_info.type == H5O_TYPE_GROUP && gname[strlen(gname)-1] != '/') {
      Rprintf("%s/\n", gname);
  } else {
      Rprintf("%s\n", gname);
  }
  
  /* Start Recursion with empty prefix */
  h5_list_recursive(group_id, "", show_attrs, show_members, show_markup, NULL);
  
  H5Oclose(group_id);
  H5Fclose(file_id);
  
  return R_NilValue;
}


/* --- LISTING --- */

typedef struct {
  SEXP        names;       /* A growing character vector, protected at `index` */
  PROTECT_INDEX index;
  R_xlen_t    n;
  size_t      bytes;
  const char *prefix;      /* For full names */
  int         show_scales;
} listing_t;

static void add_name(listing_t *list, const char *name) {
  list->bytes += strlen(name);
  if (list->bytes > MAX_NAME_BYTES) error("The names of the objects in this file are too long to list");
  if (list->n == XLENGTH(list->names))
    REPROTECT(list->names = xlengthgets(list->names, 2 * list->n), list->index);
  SET_STRING_ELT(list->names, list->n++, mkCharCE(name, CE_UTF8));
}

/* walk_file() callback for `h5_ls(recursive = TRUE)`. Lists objects, so only
 * what hard links lead to. */
static int list_object(hid_t obj_id, size_t i, void *op_data) {
  listing_t *list = (listing_t *)op_data;
  if (walked_link(i)->type != H5L_TYPE_HARD) return 0;
  if (!list->show_scales && obj_id >= 0 && H5Iget_type(obj_id) == H5I_DATASET && is_scale(obj_id)) return 0;
  
  char *path = walked_path(i, list->prefix);
  if (!path) return -1; // # nocov
  add_name(list, path);
  free(path);
  return 0;
}

/* Whether a member of a group is a dimension scale. Links to elsewhere aren't
 * followed to find out. */
static int is_scale_name(hid_t group_id, const char *name) {
  int   res = 0;
  hid_t id  = -1;
  H5E_BEGIN_TRY { id = open_object(group_id, name); } H5E_END_TRY;
  forget_refusal();
  if (id < 0) return 0;
  if (H5Iget_type(id) == H5I_DATASET) res = is_scale(id);
  H5Oclose(id);
  return res;
}

/*
 * C implementation of h5_ls().
 * Lists objects in a group, either recursively or non-recursively.
 * Objects are listed by name, or with `creation_order` in the order they were
 * created (where the group tracks it, and not recursively), as h5_read() needs
 * to rebuild lists.
 */
SEXP C_h5_ls(SEXP filename, SEXP group_name, SEXP recursive, SEXP full_names, SEXP scales, SEXP creation_order) {
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *gname = Rf_translateCharUTF8(STRING_ELT(group_name, 0));
  int by_creation   = LOGICAL(creation_order)[0];
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t group_id = open_object(file_id, gname);
  if (group_id < 0) { H5Fclose(file_id); error("Failed to open group/object: %s", gname); }
  
  listing_t list = { R_NilValue, 0, 0, 0, NULL, LOGICAL(scales)[0] };
  PROTECT_WITH_INDEX(list.names = allocVector(STRSXP, 64), &list.index);
  if (LOGICAL(full_names)[0]) list.prefix = (strcmp(gname, "/") == 0) ? "" : gname;
  
  if (LOGICAL(recursive)[0]) {
    walk_file(group_id, list_object, &list);
    free_walk();
  }
  else if (H5Iget_type(group_id) == H5I_GROUP) {
    link_list_t links = { NULL, 0, 0 };
    list_links(group_id, by_creation ? link_index(group_id) : H5_INDEX_NAME, &links);
    for (size_t i = 0; i < links.n; i++) {
      const char *name = links.x[i].name;
      if (!list.show_scales && is_scale_name(group_id, name)) continue;
      void *vmax = vmaxget();
      if (list.prefix) {
        size_t size = strlen(list.prefix) + strlen(name) + 2;
        char  *path = R_alloc(size, 1);
        snprintf(path, size, "%s/%s", list.prefix, name);
        name = path;
      }
      add_name(&list, name);
      vmaxset(vmax);
    }
    close_links(&links);
  }
  
  H5Oclose(group_id);
  H5Fclose(file_id);
  
  SEXP names = xlengthgets(list.names, list.n);
  UNPROTECT(1);
  return names;
}
