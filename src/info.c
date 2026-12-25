#include "h5lite.h"

/* --- HELPER: Map H5T to String --- */
/*
 * Translates an HDF5 type ID into a user-friendly R string (e.g., "int32", "float64").
 * It explicitly checks for Little Endian (LE) and Big Endian (BE) standard types
 * to ensure portability across systems.
 */
SEXP h5_type_to_rstr(hid_t type_id) {
  
  H5T_class_t class_id = H5Tget_class(type_id);
  
  /* Check for standard integer types (LE and BE) */
  if (class_id == H5T_INTEGER) {
    if (H5Tequal(type_id, H5T_STD_I8LE)  > 0 || H5Tequal(type_id, H5T_STD_I8BE)  > 0) return mkString("int8");
    if (H5Tequal(type_id, H5T_STD_I16LE) > 0 || H5Tequal(type_id, H5T_STD_I16BE) > 0) return mkString("int16");
    if (H5Tequal(type_id, H5T_STD_I32LE) > 0 || H5Tequal(type_id, H5T_STD_I32BE) > 0) return mkString("int32");
    if (H5Tequal(type_id, H5T_STD_I64LE) > 0 || H5Tequal(type_id, H5T_STD_I64BE) > 0) return mkString("int64");
    if (H5Tequal(type_id, H5T_STD_U8LE)  > 0 || H5Tequal(type_id, H5T_STD_U8BE)  > 0) return mkString("uint8");
    if (H5Tequal(type_id, H5T_STD_U16LE) > 0 || H5Tequal(type_id, H5T_STD_U16BE) > 0) return mkString("uint16");
    if (H5Tequal(type_id, H5T_STD_U32LE) > 0 || H5Tequal(type_id, H5T_STD_U32BE) > 0) return mkString("uint32");
    if (H5Tequal(type_id, H5T_STD_U64LE) > 0 || H5Tequal(type_id, H5T_STD_U64BE) > 0) return mkString("uint64");
  }
  
  
  /* Check for IEEE and alternative float types (LE and BE) */
  if (class_id == H5T_FLOAT) {
    if (H5Tequal(type_id, H5T_IEEE_F64LE)       > 0 || H5Tequal(type_id, H5T_IEEE_F64BE)       > 0) return mkString("float64");
    if (H5Tequal(type_id, H5T_IEEE_F32LE)       > 0 || H5Tequal(type_id, H5T_IEEE_F32BE)       > 0) return mkString("float32");
    if (H5Tequal(type_id, H5T_IEEE_F16LE)       > 0 || H5Tequal(type_id, H5T_IEEE_F16BE)       > 0) return mkString("float16");
    if (H5Tequal(type_id, H5T_FLOAT_BFLOAT16LE) > 0 || H5Tequal(type_id, H5T_FLOAT_BFLOAT16BE) > 0) return mkString("bfloat16");
  }
  
  
  if (class_id == H5T_STRING) {
    
      H5T_cset_t  cset     = H5Tget_cset(type_id);
      htri_t      is_var   = H5Tis_variable_str(type_id);
      const char *encoding = (cset == H5T_CSET_UTF8) ? "utf8" : "ascii";
      
      /* Variable Length: "ascii", "utf8" */
      if (is_var > 0) return mkString(encoding);
    
      /* Fixed Length: "ascii[10]", "utf8[100]" */
      char buffer[128];
      size_t size = H5Tget_size(type_id);
      snprintf(buffer, sizeof(buffer), "%s[%lu]", encoding, (unsigned long)size);
      return mkString(buffer);
  }
  
  
  if (class_id == H5T_COMPOUND) {
      /* Number of elements: "compound[10]" */
      char buffer[128];
      size_t size = H5Tget_nmembers(type_id);
      snprintf(buffer, sizeof(buffer), "compound[%lu]", (unsigned long)size);
      return mkString(buffer);
  }
  
  
  /* Handle other classes */
  switch(class_id) {
    case H5T_COMPLEX:   return mkString("complex");
    case H5T_OPAQUE:    return mkString("opaque");
    case H5T_ENUM:      return mkString("enum");
    case H5T_COMPOUND:  return mkString("compound");  // # nocov
    case H5T_INTEGER:   return mkString("int");       // # nocov
    case H5T_FLOAT:     return mkString("float");     // # nocov
    case H5T_STRING:    return mkString("string");    // # nocov
    case H5T_TIME:      return mkString("time");      // # nocov
    case H5T_NCLASSES:  return mkString("nclasses");  // # nocov
    case H5T_NO_CLASS:  return mkString("no_class");  // # nocov
    case H5T_BITFIELD:  return mkString("bitfield");  // # nocov
    case H5T_REFERENCE: return mkString("reference"); // # nocov
    case H5T_VLEN:      return mkString("vlen");      // # nocov
    case H5T_ARRAY:     return mkString("array");     // # nocov
  }
  
  return mkString("unknown"); // # nocov
}


/* --- TYPEOF DATASET --- */
SEXP C_h5_typeof(SEXP filename, SEXP dset_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *dname = Rf_translateCharUTF8(STRING_ELT(dset_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t dset_id = open_dataset(file_id, dname, NEED_NOTHING);
  if (dset_id < 0) {
    H5Fclose(file_id);
    error("Failed to open dataset: %s", dname);
  }
  
  /* First, check for a NULL dataspace, which overrides the data type.
   * A NULL dataspace implies the dataset exists but holds no data. A virtual
   * dataset can't have one, and might need other files to tell its extent.
   */
  H5S_class_t space_class = H5S_SIMPLE;
  if (!is_virtual(dset_id)) {
    hid_t space_id = H5Dget_space(dset_id);
    space_class = H5Sget_simple_extent_type(space_id);
    H5Sclose(space_id);
  }
  if (space_class == H5S_NULL) {
    H5Dclose(dset_id); H5Fclose(file_id);
    return mkString("null");
  }
  
  hid_t type_id = H5Dget_type(dset_id);
  SEXP  result  = h5_type_to_rstr(type_id);
  
  H5Tclose(type_id); H5Dclose(dset_id); H5Fclose(file_id);
  return result;
}


/* --- TYPEOF ATTRIBUTE --- */
SEXP C_h5_typeof_attr(SEXP filename, SEXP obj_name, SEXP attr_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(obj_name, 0));
  const char *aname = Rf_translateCharUTF8(STRING_ELT(attr_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t attr_id = open_attribute(file_id, oname, aname);
  if (attr_id < 0) { // # nocov start
    H5Fclose(file_id);
    error("Failed to open attribute: %s", aname);
  } // # nocov end
  
  /* First, check for a NULL dataspace */
  hid_t space_id = H5Aget_space(attr_id);
  H5S_class_t space_class = H5Sget_simple_extent_type(space_id);
  H5Sclose(space_id);
  if (space_class == H5S_NULL) {
    H5Aclose(attr_id); H5Fclose(file_id);
    return mkString("null");
  }
  
  hid_t type_id = H5Aget_type(attr_id);
  SEXP  result  = h5_type_to_rstr(type_id);
  
  H5Tclose(type_id); H5Aclose(attr_id); H5Fclose(file_id);
  return result;
}

/* --- DIM DATASET --- */
SEXP C_h5_dim(SEXP filename, SEXP dset_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *dname = Rf_translateCharUTF8(STRING_ELT(dset_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t dset_id = open_dataset(file_id, dname, NEED_EXTENT);
  if (dset_id < 0) {
    H5Fclose(file_id);
    error("Failed to open dataset: %s", dname);
  }
  
  hid_t space_id = H5Dget_space(dset_id);
  hid_t type_id  = H5Dget_type(dset_id);
  int   ndims    = H5Sget_simple_extent_ndims(space_id);
  
  if (ndims < 0) { // # nocov start
    H5Tclose(type_id); H5Sclose(space_id); H5Dclose(dset_id); H5Fclose(file_id);
    error("Failed to get dataset space: %s", dname);
  } // # nocov end
  
  SEXP result;
  
  /* * Special Case: 1D Compound Dataset (Data Frame)
   * In HDF5, this is 1D (rows). In R, it's 2D (rows, cols).
   * We return c(rows, cols).
   */
  if (H5Tget_class(type_id) == H5T_COMPOUND && ndims == 1) {
    result = PROTECT(allocVector(REALSXP, 2));
    hsize_t dims[1];
    H5Sget_simple_extent_dims(space_id, dims, NULL);
    REAL(result)[0] = (double)dims[0];
    REAL(result)[1] = H5Tget_nmembers(type_id);
  } 
  /* Standard Case: Atomic Dataset */
  else {
    result = PROTECT(allocVector(REALSXP, ndims));
    if (ndims > 0) {
      hsize_t *dims = (hsize_t *)R_alloc(ndims, sizeof(hsize_t));
      H5Sget_simple_extent_dims(space_id, dims, NULL);
      for (int i = 0; i < ndims; i++) {
        /* Return dims exactly as HDF5 reports them (C-order).
         * Note: R usually expects transposed dims, but h5ls() typically reports strict HDF5 dims.
         */
        REAL(result)[i] = (double)dims[i];
      }
    }
  }
  
  H5Tclose(type_id); H5Sclose(space_id); H5Dclose(dset_id); H5Fclose(file_id);
  UNPROTECT(1);
  return result;
}

/* --- DIM ATTRIBUTE --- */
SEXP C_h5_dim_attr(SEXP filename, SEXP obj_name, SEXP attr_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(obj_name, 0));
  const char *aname = Rf_translateCharUTF8(STRING_ELT(attr_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t attr_id = open_attribute(file_id, oname, aname);
  if (attr_id < 0) { H5Fclose(file_id); error("Failed to open attribute: %s", aname); }
  
  hid_t space_id = H5Aget_space(attr_id);
  hid_t type_id  = H5Aget_type(attr_id);
  int   ndims    = H5Sget_simple_extent_ndims(space_id);
  
  if (ndims < 0) { // # nocov start
    H5Tclose(type_id); H5Sclose(space_id); H5Aclose(attr_id); H5Fclose(file_id);
    error("Failed to get attribute space: %s", aname);
  } // # nocov end
  
  SEXP result;
  
  /* Special Case: 1D Compound Attribute (treated as data.frame) */
  if (H5Tget_class(type_id) == H5T_COMPOUND && ndims == 1) {
    result = PROTECT(allocVector(REALSXP, 2));
    hsize_t dims[1];
    H5Sget_simple_extent_dims(space_id, dims, NULL);
    REAL(result)[0] = (double)dims[0];
    REAL(result)[1] = H5Tget_nmembers(type_id);
  } else {
    result = PROTECT(allocVector(REALSXP, ndims));
    if (ndims > 0) {
      hsize_t *dims = (hsize_t *)R_alloc(ndims, sizeof(hsize_t));
      H5Sget_simple_extent_dims(space_id, dims, NULL);
      for (int i = 0; i < ndims; i++) {
        REAL(result)[i] = (double)dims[i];
      }
    }
  }
  
  H5Tclose(type_id); H5Sclose(space_id); H5Aclose(attr_id); H5Fclose(file_id);
  UNPROTECT(1);
  return result;
}

/* --- EXISTS --- */
/*
 * Checks for the existence of a file, link (dataset/group), or attribute.
 * Returns TRUE/FALSE (Logical) instead of throwing errors.
 */
SEXP C_h5_exists(SEXP filename, SEXP obj_name, SEXP attr_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(obj_name, 0));
  
  int    refused = 0;
  htri_t result  = 0; // Default to FALSE
  
  /* Suppress all HDF5 errors for this function.
   * If opening fails, we simply want to return FALSE.
   */
  H5E_BEGIN_TRY {
    
    /* Try to open the file. */
    hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
    
    if (file_id >= 0) { /* File is valid HDF5 */
      if (attr_name != R_NilValue) { /* Check if the attribute exists */
        const char *aname = Rf_translateCharUTF8(STRING_ELT(attr_name, 0));
        refused = !check_path(file_id, oname, 1);
        if (!refused) result = H5Aexists_by_name(file_id, oname, aname, h5_lapl);
      }
      else { /* Check if the link exists (dataset, group, external link, etc.) */
        refused = !check_path(file_id, oname, 0);
        if (!refused) result = H5Lexists(file_id, oname, h5_lapl);
      }
      H5Fclose(file_id);
    }
  } H5E_END_TRY;
  
  /* What is in the other file isn't known */
  if (refused) error("Failed to look for object: %s", oname);
  
  return ScalarLogical(result > 0);
}

/* --- HELPER: Check object type --- */
static int check_obj_type(const char *fname, const char *oname, H5O_type_t check_type) {
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) return 0;
  
  int result = 0;
  
  // Suppress errors for H5Oget_info_by_name
  H5E_BEGIN_TRY {
    H5O_info_t oinfo;
    /* HDF5 1.12.0 API: H5O_INFO_BASIC is faster if we only need the type */
    if (check_path(file_id, oname, 1) &&
        H5Oget_info_by_name(file_id, oname, &oinfo, H5O_INFO_BASIC, h5_lapl) >= 0)
      result = (oinfo.type == check_type);
  } H5E_END_TRY;
  
  /* A link to another file is neither a group nor a dataset, here */
  forget_refusal();
  
  H5Fclose(file_id);
  return result;
}

/* --- IS GROUP --- */
SEXP C_h5_is_group(SEXP filename, SEXP name) {
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(name, 0));
  int is_group = check_obj_type(fname, oname, H5O_TYPE_GROUP);
  return ScalarLogical(is_group);
}

/* --- IS DATASET --- */
SEXP C_h5_is_dataset(SEXP filename, SEXP name) {
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(name, 0));
  int is_dataset = check_obj_type(fname, oname, H5O_TYPE_DATASET);
  return ScalarLogical(is_dataset);
}

/* --- NAMES --- */
/*
 * Retrieves names associated with a dataset/attribute.
 * 1. For Compound types (Data Frames), returns the column names.
 * 2. For Atomic Datasets, looks for Dimension Scales (e.g., "rownames") to behave like `names()`.
 */
SEXP C_h5_names(SEXP filename, SEXP dset_name, SEXP attr_name ) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *dname = Rf_translateCharUTF8(STRING_ELT(dset_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t loc_id;
  hid_t type_id;
  int is_dataset = 0;
  int refused    = 0;
  
  /* --- 1. Open Object (Dataset or Attribute) --- */
  if (attr_name != R_NilValue) {
    const char *aname = Rf_translateCharUTF8(STRING_ELT(attr_name, 0));
    loc_id = open_attribute(file_id, dname, aname);
    if (loc_id < 0) { H5Fclose(file_id); error("Failed to open attribute: %s", aname); }
    type_id = H5Aget_type(loc_id);
    is_dataset = 0; /* Attributes cannot have Dimension Scales */
  } else {
    loc_id = open_dataset(file_id, dname, NEED_EXTENT);
    if (loc_id < 0) { H5Fclose(file_id); error("Failed to open dataset: %s", dname); }
    type_id = H5Dget_type(loc_id);
    is_dataset = 1;
  }
  
  H5T_class_t class_id = H5Tget_class(type_id);
  SEXP result = R_NilValue;
  
  /* --- 2. Handle Compound Types (Data Frames) --- */
  /* This works for both Datasets and Attributes. Returns member (column) names. */
  if (class_id == H5T_COMPOUND) {
    int n_members = H5Tget_nmembers(type_id);
    if (n_members >= 0) {
      result = PROTECT(allocVector(STRSXP, n_members));
      for (int i = 0; i < n_members; i++) {
        char *name = H5Tget_member_name(type_id, i);
        if (name) { SET_STRING_ELT(result, i, mkCharCE(name, CE_UTF8)); }
        else      { SET_STRING_ELT(result, i, NA_STRING); } // # nocov
        H5free_memory(name);
      }
      UNPROTECT(1); /* Unprotect result before returning (re-protected below if needed) */
    }
    /* Re-protect for consistency with the shared return path below */
    if (result != R_NilValue) PROTECT(result);
  }
  
  /* --- 3. Handle Atomic Datasets (Dimension Scales) --- */
  else if (is_dataset) {
    
    hid_t space_id = H5Dget_space(loc_id);
    int rank = H5Sget_simple_extent_ndims(space_id);
    H5Sclose(space_id);
    
    if (rank > 0) {
      /* Determine which dimension scale to look for.
       * 1D Dataset: Dim 0 (the only dimension) -> acts like names(vector).
       * 2D+ Dataset: Dim 1 (Columns) -> acts like colnames(matrix). */
      unsigned int dim_idx = (rank == 1) ? 0 : 1;
      
      /* Check if there are any scales attached to this dimension */
      hid_t scale_id;
      if (scale_rank(loc_id) == rank && open_scales(loc_id, (int)dim_idx, &scale_id, 1) == 1) {
        
        hid_t s_type = H5Dget_type(scale_id);
        refused = !check_dataset(scale_id, dname, NEED_VALUES);
        
        /* Only use String scales for names */
        if (!refused && H5Tget_class(s_type) == H5T_STRING) {
          hid_t s_space = H5Dget_space(scale_id);
          int s_rank    = H5Sget_simple_extent_ndims(s_space);
          hsize_t *s_dims = (hsize_t *)R_alloc(s_rank > 0 ? s_rank : 1, sizeof(hsize_t));
          if (s_rank > 0) H5Sget_simple_extent_dims(s_space, s_dims, NULL);
          
          hsize_t total;
          if (!count_elements(s_rank, s_dims, H5Tget_size(s_type), &total))
            error("Names are too large to read: %s", dname);
          
          result = read_character(scale_id, 1, s_type, s_space, s_rank, s_dims, total, H5S_ALL, H5S_ALL);
          
          /* read_character returns an unprotected SEXP, so protect it */
          if (result != R_NilValue) PROTECT(result);
          
          H5Sclose(s_space);
        }
        
        H5Tclose(s_type);
        H5Dclose(scale_id);
      }
    }
  }
  
  /* --- Cleanup --- */
  H5Tclose(type_id);
  if (attr_name != R_NilValue) { H5Aclose(loc_id); }
  else                         { H5Dclose(loc_id); }
  H5Fclose(file_id);
  
  /* --- Return --- */
  if (refused) error("Failed to read names of dataset: %s", dname);
  if (result != R_NilValue) UNPROTECT(1);
  if (TYPEOF(result) == CHARSXP) error("Error reading names of dataset '%s'\n%s", dname, CHAR(result));
  return result;
}



/*
 * H5Aiterate callback for listing attribute names.
 * Used by C_h5_attr_names.
 */
static herr_t op_attr_cb(hid_t location_id, const char *attr_name, const H5A_info_t *ainfo, void *op_data) {
  h5_op_data_t *data = (h5_op_data_t *)op_data;
  if (data->names != R_NilValue) {
    SET_STRING_ELT(data->names, data->idx, mkCharCE(attr_name, CE_UTF8));
    data->idx++;
  }
  return 0;
}


/*
 * C implementation of h5_attr_names().
 * Lists the names of all attributes on a given object.
 */
SEXP C_h5_attr_names(SEXP filename, SEXP obj_name) {
  
  const char *fname = Rf_translateCharUTF8(STRING_ELT(filename, 0));
  const char *oname = Rf_translateCharUTF8(STRING_ELT(obj_name, 0));
  
  hid_t file_id = open_file(fname, H5F_ACC_RDONLY);
  if (file_id < 0) error("Failed to open file: %s", fname);
  
  hid_t obj_id = open_object(file_id, oname);
  if (obj_id < 0) { H5Fclose(file_id); error("Failed to open object: %s", oname); }
  
  /* Get the number of attributes on the object. */
  H5O_info_t oinfo;
  herr_t     status = H5Oget_info(obj_id, &oinfo, H5O_INFO_NUM_ATTRS);
  if (status < 0) { // # nocov start
    H5Oclose(obj_id); H5Fclose(file_id);
    error("Failed to get object info");
  } // # nocov end
  
  hsize_t n_attrs = oinfo.num_attrs;
  SEXP result;
  
  /* Allocate the result vector and use H5Aiterate to fill it. */
  if (n_attrs > 0) {
    PROTECT(result = allocVector(STRSXP, (R_xlen_t)n_attrs));
    h5_op_data_t op_data;
    op_data.names = result;
    op_data.idx = 0;
    H5Aiterate2(obj_id, attr_index(obj_id), H5_ITER_INC, NULL, op_attr_cb, &op_data);
  } else {
    PROTECT(result = allocVector(STRSXP, 0));
  }
  
  H5Oclose(obj_id);
  H5Fclose(file_id);
  
  UNPROTECT(1);
  return result;
}
