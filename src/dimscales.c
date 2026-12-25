#include "h5lite.h"


/* --- HELPERS --- */

/* Helper function to set the 'dim' attribute on an R object. */
void set_r_dimensions(SEXP result, int ndims, hsize_t *dims) {
  if (ndims > 1 && dims != NULL) {
    SEXP dim_sexp;
    PROTECT(dim_sexp = allocVector(INTSXP, ndims));
    for (int i = 0; i < ndims; i++) {
      INTEGER(dim_sexp)[i] = (int)dims[i];
    }
    setAttrib(result, R_DimSymbol, dim_sexp);
    UNPROTECT(1);
  }
}

/* --- FINDING SCALES --- */

/*
 * HDF5's own functions for this (H5DSis_scale(), H5DSiterate_scales(), ...) read
 * the attributes that hold it into buffers of the size these should need. A file
 * can have them be any size and type, which then overwrites memory. So h5lite
 * reads them itself, and gives datasets to the H5DS functions that write only
 * after has_sound_class(), scale_rank() and scale_ref_count() have found the
 * attributes sound.
 */

/* Is a dataset a dimension scale? */
int is_scale(hid_t dset_id) {
  if (H5Aexists(dset_id, "CLASS") <= 0) return 0;
  hid_t attr_id = H5Aopen(dset_id, "CLASS", H5P_DEFAULT);
  if (attr_id < 0) return 0;

  const char *want     = "DIMENSION_SCALE";
  hid_t       type_id  = H5Aget_type(attr_id);
  hid_t       space_id = H5Aget_space(attr_id);
  int         res      = 0;

  if (H5Sget_simple_extent_npoints(space_id) == 1 && H5Tget_class(type_id) == H5T_STRING) {
    if (H5Tis_variable_str(type_id) > 0) {
      char *val = NULL;
      if (H5Aread(attr_id, type_id, &val) >= 0) {
        res = val && strcmp(val, want) == 0;
        H5Treclaim(type_id, space_id, H5P_DEFAULT, &val);
      }
    }
    else if (H5Tget_strpad(type_id) == H5T_STR_NULLTERM && H5Tget_size(type_id) == 16) {
      char val[17] = "";
      res = H5Aread(attr_id, type_id, val) >= 0 && strcmp(val, want) == 0;
    }
  }

  H5Sclose(space_id); H5Tclose(type_id); H5Aclose(attr_id);
  return res;
}

/* Whether the attribute that is_scale() reads is one H5DSis_scale() can: that is
 * what each H5DS function does first. */
int has_sound_class(hid_t dset_id) {
  if (H5Aexists(dset_id, "CLASS") <= 0) return 1;
  hid_t attr_id = H5Aopen(dset_id, "CLASS", H5P_DEFAULT);
  if (attr_id < 0) return 0;
  hid_t space_id = H5Aget_space(attr_id);
  int   sound    = H5Sget_simple_extent_npoints(space_id) == 1;
  H5Sclose(space_id); H5Aclose(attr_id);
  return sound;
}

/* Opens a dataset's DIMENSION_LIST attribute if it is a list of references to
 * objects for each of `n` dimensions. */
static hid_t open_dimension_list(hid_t dset_id, int *n) {
  if (H5Aexists(dset_id, "DIMENSION_LIST") <= 0) return -1;
  hid_t attr_id = H5Aopen(dset_id, "DIMENSION_LIST", H5P_DEFAULT);
  if (attr_id < 0) return -1;

  hid_t    type_id  = H5Aget_type(attr_id);
  hid_t    space_id = H5Aget_space(attr_id);
  hssize_t n_points = H5Sget_simple_extent_npoints(space_id);
  int      sound    = 0;
  if (H5Tget_class(type_id) == H5T_VLEN && n_points > 0 && n_points <= H5S_MAX_RANK) {
    hid_t ref_id = H5Tget_super(type_id);
    sound = H5Tequal(ref_id, H5T_STD_REF_OBJ) > 0;
    H5Tclose(ref_id);
  }
  H5Sclose(space_id); H5Tclose(type_id);

  if (!sound) { H5Aclose(attr_id); return -1; }
  *n = (int)n_points;
  return attr_id;
}

/* The number of dimensions that a dataset can have scales for, or 0. */
int scale_rank(hid_t dset_id) {
  int   n       = 0;
  hid_t attr_id = open_dimension_list(dset_id, &n);
  if (attr_id >= 0) H5Aclose(attr_id);
  return n;
}

/*
 * Opens up to `max` of the scales attached to dimension `dim`, and returns how
 * many. These are references, so the scales can be datasets that nothing else
 * leads to; they are always in the same file, but their values may not be.
 */
int open_scales(hid_t dset_id, int dim, hid_t *scale_ids, int max) {
  int   n = 0, rank = 0;
  hid_t attr_id = open_dimension_list(dset_id, &rank);
  if (attr_id < 0) return 0;

  if (dim < rank) {
    hvl_t lists[H5S_MAX_RANK];
    memset(lists, 0, sizeof(lists));
    hid_t type_id  = H5Tvlen_create(H5T_STD_REF_OBJ);
    hid_t space_id = H5Aget_space(attr_id);
    H5E_BEGIN_TRY {
      if (H5Aread(attr_id, type_id, lists) >= 0) {
        hobj_ref_t *refs = (hobj_ref_t *)lists[dim].p;
        for (size_t i = 0; i < lists[dim].len && n < max; i++) {
          hid_t id = H5Rdereference2(dset_id, h5_dapl, H5R_OBJECT, &refs[i]);
          if      (id < 0)                           break;
          else if (H5Iget_type(id) == H5I_DATASET)   scale_ids[n++] = id;
          else                                     { H5Oclose(id); break; }
        }
        H5Treclaim(type_id, space_id, H5P_DEFAULT, lists);
      }
    } H5E_END_TRY;
    H5Sclose(space_id); H5Tclose(type_id);
  }

  H5Aclose(attr_id);
  return n;
}

/* Number of datasets a dimension scale is attached to, 0 if that isn't recorded
 * the way HDF5 does. */
int scale_ref_count(hid_t scale_id) {
  if (H5Aexists(scale_id, "REFERENCE_LIST") <= 0) return 0;
  hid_t attr_id = H5Aopen(scale_id, "REFERENCE_LIST", H5P_DEFAULT);
  if (attr_id < 0) return 0;

  hid_t type_id  = H5Aget_type(attr_id);
  hid_t space_id = H5Aget_space(attr_id);
  int   n        = 0;
  if (H5Tget_class(type_id) == H5T_COMPOUND && H5Tget_nmembers(type_id) == 2) {
    hid_t ref_id = H5Tget_member_type(type_id, 0);
    hid_t dim_id = H5Tget_member_type(type_id, 1);
    if (H5Tequal(ref_id, H5T_STD_REF_OBJ) > 0 && H5Tget_class(dim_id) == H5T_INTEGER && H5Tget_size(dim_id) <= sizeof(int))
      n = (int)H5Sget_simple_extent_npoints(space_id);
    H5Tclose(ref_id); H5Tclose(dim_id);
  }
  H5Sclose(space_id); H5Tclose(type_id); H5Aclose(attr_id);
  return n;
}


/* --- ATOMIC DATASET DIMENSION SCALES READER --- */
/*
 * Reads Dimension Scales attached to a dataset and converts them into R 
 * dimnames (list of character vectors).
 * @return 0 if the values of one can't be read without opening another file.
 */
int read_r_dimscales(hid_t dset_id, const char *dname, int rank, SEXP result, hsize_t *offset, hsize_t *mem_dims) {
  if (rank == 0 || scale_rank(dset_id) != rank) return 1;
  
  SEXP dimnames_list = R_NilValue;
  int has_any_scale = 0;

  if (rank == 1) { dimnames_list = PROTECT(allocVector(VECSXP, 1)); }
  else           { dimnames_list = PROTECT(allocVector(VECSXP, rank)); }

  /* The dataset's full extent, to check each scale's length against */
  hsize_t *full_dims  = (hsize_t *)R_alloc(rank, sizeof(hsize_t));
  hid_t    dset_space = H5Dget_space(dset_id);
  H5Sget_simple_extent_dims(dset_space, full_dims, NULL);
  H5Sclose(dset_space);

  for (int i = 0; i < rank; i++) {
    hid_t scale_id;
    if (open_scales(dset_id, i, &scale_id, 1) == 1) {
      if (!check_dataset(scale_id, dname, NEED_VALUES)) {
        H5Dclose(scale_id);
        UNPROTECT(1);
        return 0;
      }
      hid_t ftype = H5Dget_type(scale_id);
      hid_t space = H5Dget_space(scale_id);
      
      int s_ndims = H5Sget_simple_extent_ndims(space);
      hsize_t *s_dims = (hsize_t*)R_alloc(s_ndims > 0 ? s_ndims : 1, sizeof(hsize_t));
      if(s_ndims > 0) H5Sget_simple_extent_dims(space, s_dims, NULL);

      /* Only a 1D scale with one label per element can serve as names */
      if (s_ndims != 1 || s_dims[0] != full_dims[i]) {
        H5Tclose(ftype); H5Sclose(space); H5Dclose(scale_id);
        continue;
      }

      hid_t scale_mem_space = H5S_ALL;
      hsize_t total = 1;
      
      /* Apply hyperslab to the 1D scale matching dimension i */
      if (offset != NULL && mem_dims != NULL && s_ndims == 1) {
        hsize_t s_offset[1] = { offset[i] };
        hsize_t s_count[1]  = { mem_dims[i] };
        H5Sselect_hyperslab(space, H5S_SELECT_SET, s_offset, NULL, s_count, NULL);
        scale_mem_space = H5Screate_simple(1, s_count, NULL);
        total     = s_count[0];
        s_dims[0] = s_count[0];
      } else {
        for(int k=0; k<s_ndims; k++) total *= s_dims[k];
      }
      
      /* Only use string scales as R dimnames */
      if (H5Tget_class(ftype) == H5T_STRING) {
        SEXP names_vec = PROTECT(read_character(scale_id, 1, ftype, space, s_ndims, s_dims, total, scale_mem_space, space));
        
        if (TYPEOF(names_vec) == STRSXP && (hsize_t)XLENGTH(names_vec) == total) {
          SET_VECTOR_ELT(dimnames_list, i, names_vec);
          has_any_scale = 1;
        }
        UNPROTECT(1);
      }
      if (scale_mem_space != H5S_ALL) H5Sclose(scale_mem_space);
      H5Tclose(ftype); H5Sclose(space); H5Dclose(scale_id); 
    }
  }
  
  if (has_any_scale) {
    if (rank == 1 && getAttrib(result, R_DimSymbol) == R_NilValue) {
      SEXP names = VECTOR_ELT(dimnames_list, 0);
      if (names != R_NilValue) { setAttrib(result, R_NamesSymbol, names); }
    } else {
      setAttrib(result, R_DimNamesSymbol, dimnames_list);
    }
  }
  UNPROTECT(1); 
  return 1;
}


/* --- DIMENSION SCALES WRITER (ATOMIC) --- */

/*
 * Checks if the SEXP has `names` or `dimnames` and creates/attaches HDF5 Dimension Scales.
 * Used for atomic vectors, matrices, and arrays.
 */
void write_r_dimscales(hid_t loc_id, hid_t dset_id, const char *dname, SEXP data) {
  
  /* Handle matrices and arrays (Detected by presence of 'dim' attribute) */
  if (getAttrib(data, R_DimSymbol) != R_NilValue) {
    SEXP dimnames = getAttrib(data, R_DimNamesSymbol);
    
    if (dimnames != R_NilValue && TYPEOF(dimnames) == VECSXP) {
      
      SEXP dims = getAttrib(data, R_DimSymbol);
      int rank = (int)XLENGTH(dims);
      
      /* Rank 2 is treated as a Matrix (rownames, colnames) */
      if (rank == 2) {
        if (XLENGTH(dimnames) == 2) {
          for (int i = 0; i < 2; i++) {
            char scale_name[1024];
            SEXP dlabels = VECTOR_ELT(dimnames, i);
            
            /* Skip NULL dimnames (e.g. only colnames set, rownames NULL) */
            if (dlabels == R_NilValue) continue; 
            
            if      (i == 0) { snprintf(scale_name, sizeof(scale_name), "%s_rownames", dname); }
            else if (i == 1) { snprintf(scale_name, sizeof(scale_name), "%s_colnames", dname); }
            
            write_single_scale(loc_id, dset_id, scale_name, dlabels, (unsigned)i);
          }
        }
      } 
      /* Rank != 2 is treated as an Array */
      else {
        if (XLENGTH(dimnames) == rank) {
          for (int i = 0; i < rank; i++) {
            char scale_name[1024];
            SEXP dlabels = VECTOR_ELT(dimnames, i);
            
            if (dlabels == R_NilValue) continue;
            
            snprintf(scale_name, sizeof(scale_name), "%s_dimnames_%d", dname, i + 1);
            write_single_scale(loc_id, dset_id, scale_name, dlabels, (unsigned)i);
          }
        }
      }
    }
  }
  
  else {
    /* Handle atomic vectors (names) */
    SEXP names = getAttrib(data, R_NamesSymbol);
    if (names != R_NilValue && TYPEOF(names) == STRSXP && XLENGTH(names) > 0) {
      char scale_name[1024];
      snprintf(scale_name, sizeof(scale_name), "%s_names", dname);
      write_single_scale(loc_id, dset_id, scale_name, names, 0);
    }
  }
}


/* --- DIMENSION SCALES HELPER --- */
/*
 * Creates a string dataset and attaches it as a Dimension Scale to the parent dataset.
 * * 1. Creates a new dataset (e.g., "dset_rownames") with UTF-8 strings.
 * 2. Marks it as a Dimension Scale using H5DSset_scale.
 * 3. Attaches it to the main dataset using H5DSattach_scale.
 */
void write_single_scale(hid_t loc_id, hid_t dset_id, const char *scale_name, SEXP labels, unsigned int dim_idx) {
  
  if (labels == R_NilValue || TYPEOF(labels) != STRSXP || XLENGTH(labels) == 0) return;

  /* 1. Reuse the name only if it holds a scale nothing else uses; otherwise
   * (user data, a group, or another dataset's scale) pick a free name. */
  char name[1024];
  int  reuse = 0;
  H5E_BEGIN_TRY {
    if (H5Lexists(loc_id, scale_name, h5_lapl) > 0) {
      hid_t old_id = open_dataset(loc_id, scale_name, NEED_NOTHING);
      if (old_id >= 0) {
        reuse = is_scale(old_id) && scale_ref_count(old_id) == 0;
        H5Dclose(old_id);
      }
    }
  } H5E_END_TRY;

  if (reuse) { H5Ldelete(loc_id, scale_name, h5_lapl); snprintf(name, sizeof(name), "%s", scale_name); }
  else       { free_link_name(loc_id, scale_name, name, sizeof(name)); }
  scale_name = name;

  /* 2. Create the dataset for the labels */
  hsize_t scale_dim  = (hsize_t)XLENGTH(labels);
  hid_t space_id     = H5Screate_simple(1, &scale_dim, NULL);
  hid_t file_type_id = H5Tcopy(H5T_C_S1);
  H5Tset_size(file_type_id, H5T_VARIABLE);
  H5Tset_cset(file_type_id, H5T_CSET_UTF8);
  
  /* Create property list to ensure the SCALE NAME is UTF-8 */
  hid_t lcpl_id = H5Pcreate(H5P_LINK_CREATE);
  H5Pset_char_encoding(lcpl_id, H5T_CSET_UTF8);
  
  hid_t scale_dset_id = H5Dcreate2(loc_id, scale_name, file_type_id, space_id, lcpl_id, H5P_DEFAULT, h5_dapl);
  
  H5Pclose(lcpl_id);
  
  if (scale_dset_id >= 0) {
    /* 3. Write the strings */
    write_atomic_dataset(scale_dset_id, labels, "utf8", 1, &scale_dim);
    
    /* 4. Convert to Dimension Scale */
    H5DSset_scale(scale_dset_id, NULL);
    
    /* 5. Attach to main dataset */
    H5DSattach_scale(dset_id, scale_dset_id, dim_idx);
    
    H5Dclose(scale_dset_id);
  }
  H5Tclose(file_type_id);
  H5Sclose(space_id);
}
