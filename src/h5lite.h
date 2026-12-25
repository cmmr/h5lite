#ifndef H5LITE_H
#define H5LITE_H

#include <R.h>
#include <Rinternals.h>
#include <hdf5.h>
#include <H5DSpublic.h> /* Dimension Scales */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdint.h>

/* For mapping the user's `as` argument. */
typedef enum {
  R_TYPE_NOMATCH,
  R_TYPE_NULL,
  R_TYPE_AUTO,
  R_TYPE_LOGICAL,
  R_TYPE_INTEGER,
  R_TYPE_DOUBLE,
  R_TYPE_BIT64
} R_TYPE;

/* Callback struct for C_h5_attr_names. */
typedef struct {
  int idx;
  SEXP names;
} h5_op_data_t;

/* One link of a group. */
typedef struct {
  char       *name;
  size_t      parent;        /* The link to its group, in a walk */
  H5L_type_t  type;
  H5O_token_t token;         /* What a hard link leads to */
  char       *file, *object; /* What an external link leads to, or NULL */
} link_t;

typedef struct {
  link_t *x;
  size_t  n, cap;
} link_list_t;

/* Callback for walk_file(): link `i` of the walk and, if it is a hard link that
 * leads to one, an object. Returns non-zero to stop. */
typedef int (*walk_fn)(hid_t obj_id, size_t i, void *op_data);
#define NO_PARENT ((size_t)-1)

/* The most bytes of names to give R at once. A small file with groups nested
 * deeply enough has many times its own size in paths. */
#define MAX_NAME_BYTES ((size_t)1 << 28)

/* What check_dataset() and open_dataset() are to look for. */
#define NEED_NOTHING 0
#define NEED_EXTENT  1
#define NEED_VALUES  2


/* --- data.frame.c --- */
SEXP read_data_frame(
    hid_t obj_id, const char *dname, hid_t file_type_id, hid_t space_id, SEXP rmap, 
    hid_t mem_space_id, hid_t file_space_id, hsize_t *offset, hsize_t *mem_dims);
SEXP write_dataframe(
    hid_t file_id, hid_t loc_id, const char *obj_name, SEXP data, 
    SEXP dtypes, SEXP compress, int is_attribute);

/* --- dimscales.c --- */
int is_scale(hid_t dset_id);
int has_sound_class(hid_t dset_id);
int scale_rank(hid_t dset_id);
int open_scales(hid_t dset_id, int dim, hid_t *scale_ids, int max);
int scale_ref_count(hid_t scale_id);
void set_r_dimensions(SEXP result, int ndims, hsize_t *dims);
int read_r_dimscales(hid_t dset_id, const char *dname, int rank, SEXP result, hsize_t *offset, hsize_t *mem_dims);
void write_r_dimscales(hid_t loc_id, hid_t dset_id, const char *dname, SEXP data);
void write_single_scale(hid_t loc_id, hid_t dset_id, const char *scale_name, SEXP labels, unsigned int dim_idx);

/* --- external.c --- */
extern hid_t h5_fapl, h5_lapl, h5_dapl, h5_gapl;
void init_access(void);
void forget_refusal(void);
void describe_refusal(char *out, size_t size);
hid_t open_file(const char *fname, unsigned flags);
hid_t create_file(const char *fname, hid_t fcpl_id);
int is_hdf5_file(const char *fname);
int check_path(hid_t loc_id, const char *path, int last);
hid_t open_object(hid_t loc_id, const char *path);
hid_t open_attribute(hid_t loc_id, const char *path, const char *attr);
int is_virtual(hid_t dset_id);
int check_dataset(hid_t dset_id, const char *name, int need);
hid_t open_dataset(hid_t loc_id, const char *path, int need);
herr_t list_links(hid_t group_id, H5_index_t idx, link_list_t *list);
void close_links(link_list_t *list);
int walk_file(hid_t obj_id, walk_fn fn, void *op_data);
const link_t *walked_link(size_t i);
char *walked_path(size_t i, const char *prefix);
void free_walk(void);
void free_places(void);
SEXP C_h5_refused(void);
SEXP C_h5_external(SEXP filename, SEXP obj_name);

/* --- init.c --- */
void apply_nthreads(void);

/* --- inspect.c --- */
SEXP C_h5_inspect(SEXP filename, SEXP dset_name);

/* --- info.c --- */
SEXP h5_type_to_rstr(hid_t type_id);
SEXP C_h5_typeof(SEXP filename, SEXP dset_name);
SEXP C_h5_typeof_attr(SEXP filename, SEXP obj_name, SEXP attr_name);
SEXP C_h5_dim(SEXP filename, SEXP dset_name);
SEXP C_h5_dim_attr(SEXP filename, SEXP obj_name, SEXP attr_name);
SEXP C_h5_exists(SEXP filename, SEXP obj_name, SEXP attr_name);
SEXP C_h5_is_group(SEXP filename, SEXP name);
SEXP C_h5_is_dataset(SEXP filename, SEXP name);
SEXP C_h5_names(SEXP filename, SEXP dset_name, SEXP attr_name);
SEXP C_h5_attr_names(SEXP filename, SEXP obj_name);

/* --- ls.c --- */
SEXP C_h5_str(SEXP filename, SEXP obj_name, SEXP attrs, SEXP members, SEXP markup);
H5_index_t link_index(hid_t group_id);
H5_index_t attr_index(hid_t obj_id);
SEXP C_h5_ls(SEXP filename, SEXP group_name, SEXP recursive, SEXP full_names, SEXP scales, SEXP creation_order);

/* --- organize.c --- */
SEXP C_h5_create_group(SEXP filename, SEXP group_name);
SEXP C_h5_move(SEXP filename, SEXP from_name, SEXP to_name);
SEXP C_h5_delete(SEXP filename, SEXP name);
SEXP C_h5_delete_attr(SEXP filename, SEXP obj_name, SEXP attr_name);
herr_t delete_object(hid_t file_id, const char *name);
void free_link_name(hid_t loc_id, const char *base, char *out, size_t size);

/* --- read.c --- */
SEXP C_h5_read_dataset(
    SEXP filename, SEXP dataset_name, SEXP rmap, SEXP element_name, SEXP start, SEXP count);
SEXP C_h5_read_attribute(SEXP filename, SEXP obj_name, SEXP attr_name, SEXP rmap);
SEXP read_character(
    hid_t loc_id, int is_dataset, hid_t file_type_id, hid_t space_id, int ndims, hsize_t *dims,
    hsize_t total_elements, hid_t mem_space_id, hid_t file_space_id);
void trim_spacepad(char *s);

/* --- util.c --- */
SEXP errmsg_1(const char *fmt, const char *str1);
SEXP errmsg_2(const char *fmt, const char *str1, const char *str2);
SEXP errmsg_3(const char *fmt, const char *str1, const char *str2, const char *str3);
void *get_R_data_ptr(SEXP data);
size_t get_R_el_size(SEXP data);
void h5_transpose(void *src, void *dest, int rank, hsize_t *dims, size_t el_size, int direction_to_r);
R_TYPE rtype_from_map(hid_t file_type_id, SEXP rmap, const char *el_name);
SEXP coerce_to_rtype(SEXP data, R_TYPE rtype, hid_t file_type_id);
int count_elements(int ndims, const hsize_t *dims, size_t el_size, hsize_t *total);
void int64_na_to_na_real(SEXP data, hid_t file_type_id);
R_xlen_t uint64_to_int64(void *buf, R_xlen_t n);
SEXP C_h5_open_id_count(void);
SEXP C_h5_close_all(void);

/* --- write.c --- */
SEXP C_h5_write_dataset(SEXP filename, SEXP dset_name, SEXP data, SEXP dtype, SEXP dims, SEXP compress);
SEXP C_h5_write_attribute(SEXP filename, SEXP obj_name, SEXP attr_name, SEXP data, SEXP dtype, SEXP dims);
SEXP write_atomic_dataset(hid_t obj_id, SEXP data, const char *dtype_str, int rank, hsize_t *h5_dims);

/* --- write_utils.c --- */
void apply_compression(hid_t dcpl_id, hid_t type_id, int rank, hsize_t *chunk_dims, SEXP compress);
hid_t open_or_create_file(const char *fname);
hid_t ordered_gcpl(void);
void create_parent_groups(hid_t file_id, const char *path);
hid_t create_dataspace(SEXP dims, SEXP data, int *out_rank, hsize_t **out_h5_dims);
herr_t handle_overwrite(hid_t file_id, const char *name);
herr_t handle_attribute_overwrite(hid_t file_id, hid_t obj_id, const char *attr_name);
herr_t write_buffer_to_object(hid_t obj_id, hid_t mem_type_id, void *buffer);
void calculate_chunk_dims(int rank, const hsize_t *dims, size_t type_size, SEXP compress, hsize_t *out_chunk_dims);
hid_t create_r_memory_type(SEXP data, const char *dtype);
hid_t create_h5_file_type(SEXP data, const char *dtype);
hid_t create_string_type(const char *dtype);
size_t get_fixed_byte_width(const char *dtype);
size_t utf8_fit(const char *s, size_t width);

#endif
