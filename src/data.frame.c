#include "h5lite.h"


/* --- COMPOUND (DATA FRAME) READER --- */

/* `dname` is the dataset's name, or NULL to read an attribute. */
SEXP read_data_frame(
    hid_t obj_id, const char *dname, hid_t file_type_id, hid_t space_id, SEXP rmap, 
    hid_t mem_space_id, hid_t file_space_id, hsize_t *offset, hsize_t *mem_dims) {
  
  int is_dataset = (dname != NULL);
  int ndims = H5Sget_simple_extent_ndims(space_id);
  hsize_t n_rows;
  
  /* Calculate rows (total elements) based on the memory space if hyperslabbed */
  if (mem_space_id != H5S_ALL) {
      n_rows = H5Sget_simple_extent_npoints(mem_space_id);
  } else if (ndims > 0) {
      n_rows = H5Sget_simple_extent_npoints(space_id);
  } else {
      n_rows = 1; // # nocov
  }
  
  int n_cols = H5Tget_nmembers(file_type_id);
  if (n_cols < 0) return mkChar("Failed to get number of compound members");
  
  H5T_class_t *member_classes   = (H5T_class_t *)R_alloc(n_cols, sizeof(H5T_class_t));
  R_TYPE      *member_rtypes    = (R_TYPE *)     R_alloc(n_cols, sizeof(R_TYPE));
  hid_t       *mem_member_types = (hid_t *)      R_alloc(n_cols, sizeof(hid_t));
  size_t       total_mem_size   = 0;
  size_t       max_fixed_width  = 0;
  
  SEXP result         = PROTECT(allocVector(VECSXP, n_cols));
  SEXP col_names_sexp = allocVector(STRSXP, n_cols);
  setAttrib(result, R_NamesSymbol, col_names_sexp);
  
  /* 1. Setup Types */
  for (int c = 0; c < n_cols; c++) {
    char *member_name = H5Tget_member_name(file_type_id, c);
    if (member_name) { SET_STRING_ELT(col_names_sexp, c, mkCharCE(member_name, CE_UTF8)); }
    else             { SET_STRING_ELT(col_names_sexp, c, NA_STRING); } // # nocov
    
    hid_t file_member_type = H5Tget_member_type(file_type_id, c);
    H5T_class_t file_class = H5Tget_class(file_member_type);
    member_classes[c] = file_class;
    
    member_rtypes[c] = rtype_from_map(file_member_type, rmap, member_name);
    
    if (file_class == H5T_INTEGER || file_class == H5T_FLOAT) {
      char bit64  = member_rtypes[c] == R_TYPE_BIT64;
      char uint64 = file_class == H5T_INTEGER && H5Tget_size(file_member_type) == 8 &&
                    H5Tget_sign(file_member_type) == H5T_SGN_NONE;
      /* uint64 is read unsigned so values beyond int64 can become NA, not be clamped */
      if      (bit64 && uint64) { mem_member_types[c] = H5Tcopy(H5T_NATIVE_UINT64); }
      else if (bit64)           { mem_member_types[c] = H5Tcopy(H5T_NATIVE_INT64);  }
      else                      { mem_member_types[c] = H5Tcopy(H5T_NATIVE_DOUBLE); }
    }
    else if (file_class == H5T_ENUM) {
      mem_member_types[c] = H5Tcreate(H5T_ENUM, sizeof(int));
      int n_members = H5Tget_nmembers(file_member_type);
      for (int i = 0; i < n_members; i++) {
        char *mname = H5Tget_member_name(file_member_type, i);
        int val = i + 1; /* Force 1-based index */
        H5Tenum_insert(mem_member_types[c], mname, &val);
        H5free_memory(mname);
      }
    }
    else if (file_class == H5T_STRING) {
      H5T_cset_t cset = H5Tget_cset(file_member_type);
      mem_member_types[c] = H5Tcopy(H5T_C_S1);
      
      if (H5Tis_variable_str(file_member_type)) {
        H5Tset_size(mem_member_types[c], H5T_VARIABLE);
      } else {
        size_t fixed_width = H5Tget_size(file_member_type);
        H5Tset_size(mem_member_types[c], fixed_width);
        /* Match the file's padding so full-width strings keep their last byte */
        H5Tset_strpad(mem_member_types[c], H5Tget_strpad(file_member_type));
        if (max_fixed_width < fixed_width) max_fixed_width = fixed_width;
      }
      H5Tset_cset(mem_member_types[c], cset);
    }
    else if (file_class == H5T_OPAQUE) {
      mem_member_types[c] = H5Tcopy(file_member_type);
    }
    else if (file_class == H5T_COMPLEX) {
      mem_member_types[c] = H5Tcomplex_create(H5T_NATIVE_DOUBLE);
    }
    else { // # nocov start
      for (int i = 0; i < c; i++) H5Tclose(mem_member_types[i]);
      H5Tclose(file_member_type); UNPROTECT(1);
      return errmsg_1("Unsupported member type in compound dataset: %s", Rf_translateCharUTF8(STRING_ELT(col_names_sexp, c)));
    } // # nocov end
    total_mem_size += H5Tget_size(mem_member_types[c]);
    H5free_memory(member_name);
    H5Tclose(file_member_type);
  }
  
  char *fixed_width_buffer = (char *) R_alloc(max_fixed_width + 1, sizeof(char));
  
  /* 2. Create Compound Memory Type */
  hid_t mem_type_id = H5Tcreate(H5T_COMPOUND, total_mem_size);
  size_t mem_offset = 0;
  for (int c = 0; c < n_cols; c++) {
    char *member_name = H5Tget_member_name(file_type_id, c);
    H5Tinsert(mem_type_id, member_name, mem_offset, mem_member_types[c]);
    mem_offset += H5Tget_size(mem_member_types[c]);
    H5free_memory(member_name);
  }
  
  /* 3. Read Data */
  hsize_t n_check;
  char *buffer = count_elements(1, &n_rows, total_mem_size, &n_check) ? (char *)malloc(n_rows * total_mem_size) : NULL;
  if (!buffer) { // # nocov start
    H5Tclose(mem_type_id); UNPROTECT(1);
    for (int c = 0; c < n_cols; c++) H5Tclose(mem_member_types[c]);
    return mkChar("Memory allocation failed"); 
  } // # nocov end
  
  herr_t status;
  if (is_dataset) { status = H5Dread(obj_id, mem_type_id, mem_space_id, file_space_id, H5P_DEFAULT, buffer); }
  else            { status = H5Aread(obj_id, mem_type_id, buffer); }
  
  if (status < 0) {  // # nocov start
    free(buffer); H5Tclose(mem_type_id); UNPROTECT(1);
    for (int c = 0; c < n_cols; c++) H5Tclose(mem_member_types[c]);
    return mkChar("Failed to read compound data"); 
  } // # nocov end
  
  /* 4. Unpack Buffer */
  for (int c = 0; c < n_cols; c++) {
    size_t      member_offset = H5Tget_member_offset(mem_type_id, c);
    SEXP        r_column      = R_NilValue;
    H5T_class_t mclass        = member_classes[c];
    
    if (mclass == H5T_INTEGER || mclass == H5T_FLOAT) {
      r_column = PROTECT(allocVector(REALSXP, n_rows));
      for (hsize_t r = 0; r < n_rows; r++) {
        char *src = buffer + (r * total_mem_size) + member_offset;
        double val; memcpy(&val, src, sizeof(double));
        REAL(r_column)[r] = val;
      }
      R_TYPE rtype            = member_rtypes[c];
      hid_t  file_member_type = H5Tget_member_type(file_type_id, c);
      if (rtype == R_TYPE_BIT64) {
        if (H5Tequal(mem_member_types[c], H5T_NATIVE_UINT64) > 0) {
          R_xlen_t n_over = uint64_to_int64(REAL(r_column), (R_xlen_t)n_rows);
          if (n_over > 0) warning("%.0f uint64 value(s) exceed the int64 range and were read as NA.", (double)n_over);
        }
      }
      else {
        int64_na_to_na_real(r_column, file_member_type);
      }
      if (rtype != R_TYPE_DOUBLE) {
        UNPROTECT(1);
        r_column = PROTECT(coerce_to_rtype(r_column, rtype, file_member_type));
      }
      H5Tclose(file_member_type);
    }
    else if (mclass == H5T_COMPLEX) {
      r_column = PROTECT(allocVector(CPLXSXP, n_rows));
      for (hsize_t r = 0; r < n_rows; r++) {
        char *src = buffer + (r * total_mem_size) + member_offset;
        Rcomplex val; memcpy(&val, src, sizeof(Rcomplex));
        COMPLEX(r_column)[r] = val;
      }
    }
    else if (mclass == H5T_ENUM) {
      r_column = PROTECT(allocVector(INTSXP, n_rows));
      for (hsize_t r = 0; r < n_rows; r++) {
        char *src = buffer + (r * total_mem_size) + member_offset;
        int val; memcpy(&val, src, sizeof(int));
        INTEGER(r_column)[r] = val;
      }
      hid_t file_member_type = H5Tget_member_type(file_type_id, c);
      int n_levels = H5Tget_nmembers(file_member_type);

      /* Values that match no member come back as -1 */
      int *codes = INTEGER(r_column);
      for (hsize_t r = 0; r < n_rows; r++)
        if (codes[r] < 1 || codes[r] > n_levels) codes[r] = NA_INTEGER;

      SEXP levels = PROTECT(allocVector(STRSXP, n_levels));
      for (int i = 0; i < n_levels; i++) {
        char *lname = H5Tget_member_name(file_member_type, i);
        SET_STRING_ELT(levels, i, lname ? mkCharCE(lname, CE_UTF8) : NA_STRING);
        H5free_memory(lname);
      }
      setAttrib(r_column, R_LevelsSymbol, levels);
      UNPROTECT(1);
      SEXP class_attr = PROTECT(allocVector(STRSXP, 1));
      SET_STRING_ELT(class_attr, 0, mkChar("factor"));
      setAttrib(r_column, R_ClassSymbol, class_attr);
      UNPROTECT(1);
      H5Tclose(file_member_type);
    } 
    else if (mclass == H5T_STRING) {
      r_column = PROTECT(allocVector(STRSXP, n_rows));
      
      if (H5Tis_variable_str(mem_member_types[c])) {
        for (hsize_t r = 0; r < n_rows; r++) {
          char *src = buffer + (r * total_mem_size) + member_offset;
          char *str_ptr; memcpy(&str_ptr, src, sizeof(char *)); 
          if (str_ptr) { SET_STRING_ELT(r_column, r, mkCharCE(str_ptr, CE_UTF8)); }
          else         { SET_STRING_ELT(r_column, r, NA_STRING); }
        }
      }
      else {
        size_t str_size   = H5Tget_size(mem_member_types[c]);
        int    space_pad  = H5Tget_strpad(mem_member_types[c]) == H5T_STR_SPACEPAD;
        for (hsize_t r = 0; r < n_rows; r++) {
          char *src = buffer + (r * total_mem_size) + member_offset;
          memcpy(fixed_width_buffer, src, str_size);
          fixed_width_buffer[str_size] = '\0';
          if (space_pad) trim_spacepad(fixed_width_buffer);
          SET_STRING_ELT(r_column, r, mkCharCE(fixed_width_buffer, CE_UTF8));
        }
      }
    } 
    else if (mclass == H5T_OPAQUE) {
      r_column = PROTECT(allocVector(RAWSXP, n_rows));
      for (hsize_t r = 0; r < n_rows; r++) {
        char *src = buffer + (r * total_mem_size) + member_offset;
        unsigned char val; memcpy(&val, src, sizeof(unsigned char));
        RAW(r_column)[r] = val;
      }
    }
    else { r_column = PROTECT(allocVector(LGLSXP, 0)); }  // # nocov
    
    SET_VECTOR_ELT(result, c, r_column);
    UNPROTECT(1);
  }

  /* Drop the columns mapped to "null" */
  int n_keep = 0;
  for (int c = 0; c < n_cols; c++) if (member_rtypes[c] != R_TYPE_NULL) n_keep++;
  if (n_keep < n_cols) {
    SEXP kept       = PROTECT(allocVector(VECSXP, n_keep));
    SEXP kept_names = PROTECT(allocVector(STRSXP, n_keep));
    for (int c = 0, k = 0; c < n_cols; c++) {
      if (member_rtypes[c] == R_TYPE_NULL) continue;
      SET_VECTOR_ELT(kept,       k, VECTOR_ELT(result, c));
      SET_STRING_ELT(kept_names, k, STRING_ELT(col_names_sexp, c));
      k++;
    }
    setAttrib(kept, R_NamesSymbol, kept_names);
    UNPROTECT(3); /* kept_names, kept, result */
    result = PROTECT(kept);
  }

  SEXP class_attr = PROTECT(allocVector(STRSXP, 1));
  SET_STRING_ELT(class_attr, 0, mkChar("data.frame"));
  setAttrib(result, R_ClassSymbol, class_attr);
  UNPROTECT(1); 
  
  /* --- ROW NAMES HANDLING --- */
  
  SEXP row_names_attr = PROTECT(allocVector(INTSXP, 2));
  INTEGER(row_names_attr)[0] = NA_INTEGER;
  INTEGER(row_names_attr)[1] = -n_rows; 
  
  int   refused  = 0;
  hid_t scale_id = -1;
  if (is_dataset && open_scales(obj_id, 0, &scale_id, 1) == 1) {
    if (!check_dataset(scale_id, dname, NEED_VALUES)) { refused = 1; }
    else {
      hid_t s_type   = H5Dget_type(scale_id);
      
      if (H5Tget_class(s_type) == H5T_STRING) {
        hid_t s_space = H5Dget_space(scale_id);
        int s_ndims = H5Sget_simple_extent_ndims(s_space);
        
        hid_t scale_mem_space = H5S_ALL;
        hsize_t total = H5Sget_simple_extent_npoints(s_space);

        /* Only a 1D scale with one label per row can serve as row names */
        int usable = (s_ndims == 1 && total == (hsize_t)H5Sget_simple_extent_npoints(space_id));

        /* Extract the specific scale subset mapping to our row offset/count */
        if (usable && offset != NULL && mem_dims != NULL) {
          hsize_t s_offset[1] = { offset[0] };
          hsize_t s_count[1]  = { mem_dims[0] };
          H5Sselect_hyperslab(s_space, H5S_SELECT_SET, s_offset, NULL, s_count, NULL);
          scale_mem_space = H5Screate_simple(1, s_count, NULL);
          total = s_count[0];
        }
        
        /* Safely verify the scale matches our exact row extraction count */
        if (usable && total == (hsize_t)n_rows) {
          hsize_t *s_dims = (hsize_t*)R_alloc(s_ndims > 0 ? s_ndims : 1, sizeof(hsize_t));
          if (s_ndims > 0) H5Sget_simple_extent_dims(s_space, s_dims, NULL);
          if (scale_mem_space != H5S_ALL && s_ndims == 1) s_dims[0] = mem_dims[0];
          
          SEXP scale_vals = PROTECT(read_character(scale_id, 1, s_type, s_space, s_ndims, s_dims, total, scale_mem_space, s_space));
          
          if (TYPEOF(scale_vals) == STRSXP) {
            UNPROTECT(1); 
            row_names_attr = scale_vals; 
          } else {
            UNPROTECT(1);  // # nocov
          }
        }
        if (scale_mem_space != H5S_ALL) H5Sclose(scale_mem_space);
        H5Sclose(s_space);
      }
      H5Tclose(s_type);
    }
    H5Dclose(scale_id);
  }
  
  setAttrib(result, R_RowNamesSymbol, row_names_attr);
  UNPROTECT(1); /* row_names_attr */
  
  /* --- CLEANUP (Hyperslab-safe) --- */
  hid_t reclaim_space = (mem_space_id != H5S_ALL) ? mem_space_id : space_id;
  if (is_dataset) { H5Dvlen_reclaim(mem_type_id, reclaim_space, H5P_DEFAULT, buffer); }
  else            { H5Treclaim(mem_type_id, reclaim_space, H5P_DEFAULT, buffer);      }
  free(buffer);
  
  for (int i = 0; i < n_cols; i++) H5Tclose(mem_member_types[i]);
  H5Tclose(mem_type_id);
  
  UNPROTECT(1);
  if (refused) return mkChar("Failed to read its row names");
  return result;
}


/*
 * Writes an R data.frame as a compound HDF5 object (dataset or attribute).
 *
 * This function handles the complexities of mapping R's column types to HDF5
 * compound members. It uses a "duplicate-and-coerce" strategy to safely handle
 * type promotions (e.g., integer to double for NA values) without altering the
 * user's original R object.
 */
SEXP write_dataframe(
  hid_t file_id, hid_t loc_id, const char *obj_name, SEXP data, 
  SEXP dtypes, SEXP compress, int is_attribute) {

  /* --- 1. Get data.frame properties --- */
  R_xlen_t n_cols = XLENGTH(data);
  if (n_cols == 0) return errmsg_1("Cannot write empty data.frame '%s'", obj_name);
  R_xlen_t n_rows = (n_cols > 0) ? XLENGTH(VECTOR_ELT(data, 0)) : 0;
  
  data = PROTECT(duplicate(data));
  SEXP col_names = PROTECT(getAttrib(data, R_NamesSymbol));
  
  /* --- 2. Prepare Columns, Types, and Coercion --- */
  SEXP *col_ptrs = (SEXP *) R_alloc(n_cols, sizeof(SEXP));

  hid_t *ft_members = (hid_t *) R_alloc(n_cols, sizeof(hid_t));
  hid_t *mt_members = (hid_t *) R_alloc(n_cols, sizeof(hid_t));
  
  /* Array to store the fixed byte width for each column (0 = variable length) */
  size_t *col_fixed_widths = (size_t *) R_alloc(n_cols, sizeof(size_t));
  
  size_t total_file_size = 0;
  size_t total_mem_size = 0;

  for (R_xlen_t c = 0; c < n_cols; c++) {
    SEXP r_column = VECTOR_ELT(data, c);
    const char *dtype_str = CHAR(STRING_ELT(dtypes, c));
    
    /* Pre-calculate string width. 
     * If dtype_str is e.g. "ascii[10]", this returns 10. 
     * If "ascii" or "double", returns 0. */
    col_fixed_widths[c] = get_fixed_byte_width(dtype_str);
    
    if (TYPEOF(r_column) == INTSXP || TYPEOF(r_column) == LGLSXP) {
      if (strcmp(dtype_str, "float64") == 0 ||
          strcmp(dtype_str, "float32") == 0 ||
          strcmp(dtype_str, "float16") == 0) {
        r_column = coerceVector(r_column, REALSXP);
        SET_VECTOR_ELT(data, c, r_column);
      }
    }
    
    col_ptrs[c] = r_column;

    ft_members[c] = create_h5_file_type(r_column, dtype_str);
    mt_members[c] = create_r_memory_type(r_column, dtype_str);
    
    if (ft_members[c] < 0 || mt_members[c] < 0) { // # nocov start
      for (int i = 0; i < c; i++) { H5Tclose(ft_members[i]); H5Tclose(mt_members[i]); }
      UNPROTECT(2); // data, col_names
      const char *col_name = Rf_translateCharUTF8(STRING_ELT(col_names, c));
      return errmsg_3("Could not resolve %s data type for column '%s' of object '%s'.", dtype_str, col_name, obj_name);
    } // # nocov end
    
    total_file_size += H5Tget_size(ft_members[c]);
    total_mem_size  += H5Tget_size(mt_members[c]);
  }
  
  hid_t file_type_id = H5Tcreate(H5T_COMPOUND, total_file_size);
  hid_t mem_type_id  = H5Tcreate(H5T_COMPOUND, total_mem_size);
  size_t file_offset = 0;
  size_t mem_offset  = 0;
  
  for (R_xlen_t c = 0; c < n_cols; c++) {
    const char *col_name = Rf_translateCharUTF8(STRING_ELT(col_names, c));
    if (H5Tinsert(file_type_id, col_name, file_offset, ft_members[c]) < 0 ||
        H5Tinsert(mem_type_id,  col_name, mem_offset,  mt_members[c]) < 0) { // # nocov start
      for (int i = 0; i < n_cols; i++) { H5Tclose(ft_members[i]); H5Tclose(mt_members[i]); }
      H5Tclose(file_type_id); H5Tclose(mem_type_id); UNPROTECT(2); // data, col_names
      return errmsg_2("Could not add column '%s' to compound type for '%s'.", col_name, obj_name);
    } // # nocov end
    file_offset += H5Tget_size(ft_members[c]);
    mem_offset  += H5Tget_size(mt_members[c]);
  }
  
  /* --- 3. Create C Buffer and Serialize Data --- */
  /* malloc ensures we have a block, but content is undefined. 
   * We must zero-out memory for fixed-length strings to ensure padding is clean. */
  char *buffer = (char *) malloc(n_rows * total_mem_size);
  if (!buffer) { // # nocov start
    for (int c = 0; c < n_cols; c++) { H5Tclose(ft_members[c]); H5Tclose(mt_members[c]); }
    H5Tclose(file_type_id); H5Tclose(mem_type_id); UNPROTECT(2); // data, col_names
    return errmsg_1("Memory allocation failed for data.frame buffer: %s", obj_name);
  } // # nocov end
  
  for (hsize_t r = 0; r < n_rows; r++) {
    char *row_ptr = buffer + (r * total_mem_size);
    for (R_xlen_t c = 0; c < n_cols; c++) {
      size_t col_offset = H5Tget_member_offset(mem_type_id, c);
      char *dest = row_ptr + col_offset;
      SEXP r_col = col_ptrs[c];
      
      switch (TYPEOF(r_col)) {
        case REALSXP: {
          double val = REAL(r_col)[r];
          memcpy(dest, &val, sizeof(double));
          break;
        }
        case INTSXP: {
          int int_val = INTEGER(r_col)[r];
          memcpy(dest, &int_val, sizeof(int));
          break;
        }
        case LGLSXP: {
          int lgl_val = LOGICAL(r_col)[r];
          memcpy(dest, &lgl_val, sizeof(int));
          break;
        }
        case RAWSXP: {
          unsigned char val = RAW(r_col)[r];
          memcpy(dest, &val, sizeof(unsigned char));
          break;
        }
        case CPLXSXP: {
          Rcomplex val = COMPLEX(r_col)[r];
          memcpy(dest, &val, sizeof(Rcomplex));
          break;
        }
        case STRSXP: {
          size_t width = col_fixed_widths[c];
          SEXP s = STRING_ELT(r_col, r);
          
          /* Check if this column is Fixed Length or Variable Length */
          if (width > 0) {
            /* FIXED LENGTH LOGIC */
            /* 1. Zero out the destination buffer (padding) */
            memset(dest, 0, width);
            
            /* 2. Copy data if not NA */
            if (s != NA_STRING) {
              const char *utf8_s = Rf_translateCharUTF8(s);
              /* Copy up to 'width' bytes, truncating at a character boundary.
               * A full-width string has no null terminator, which is what HDF5
               * expects for fixed-width strings. */
              memcpy(dest, utf8_s, utf8_fit(utf8_s, width));
            }
          }
          else {
            /* VARIABLE LENGTH LOGIC (POINTER) */
            const char *ptr = (s == NA_STRING) ? NULL : Rf_translateCharUTF8(s);
            memcpy(dest, &ptr, sizeof(const char *));
          }
          break;
        }
        default: { // # nocov start
          free(buffer); UNPROTECT(2); // data, col_names
          for (int i = 0; i < n_cols; i++) { H5Tclose(ft_members[i]); H5Tclose(mt_members[i]); }
          H5Tclose(file_type_id); H5Tclose(mem_type_id);
          return errmsg_1("Unsupported R column type in data.frame: %s", CHAR(STRING_ELT(dtypes, c)));
        } // # nocov end
      }
    }
  }
  
  /* --- 4. Create Dataspace and Object --- */
  hsize_t h5_dims = (hsize_t) n_rows;
  hid_t space_id = H5Screate_simple(1, &h5_dims, NULL);
  hid_t obj_id = -1;
  
  if (is_attribute) {
    hid_t acpl_id = H5Pcreate(H5P_ATTRIBUTE_CREATE);
    H5Pset_char_encoding(acpl_id, H5T_CSET_UTF8);
    
    obj_id = H5Acreate2(loc_id, obj_name, file_type_id, space_id, acpl_id, H5P_DEFAULT);
    H5Pclose(acpl_id);
  }
  else {
    hid_t lcpl_id = H5Pcreate(H5P_LINK_CREATE);
    H5Pset_create_intermediate_group(lcpl_id, 1);
    H5Pset_char_encoding(lcpl_id, H5T_CSET_UTF8);
    
    hid_t dcpl_id = H5Pcreate(H5P_DATASET_CREATE);
    H5Pset_attr_creation_order(dcpl_id, H5P_CRT_ORDER_TRACKED | H5P_CRT_ORDER_INDEXED);
    create_parent_groups(loc_id, obj_name);
    if (n_rows > 0) {
      hsize_t chunk_dims = 0;
      calculate_chunk_dims(1, &h5_dims, total_mem_size, compress, &chunk_dims);
      apply_compression(dcpl_id, file_type_id, 1, &chunk_dims, compress);
    }
    obj_id = H5Dcreate2(loc_id, obj_name, file_type_id, space_id, lcpl_id, dcpl_id, h5_dapl);
    H5Pclose(lcpl_id); H5Pclose(dcpl_id);
  }
  
  if (obj_id < 0) { // # nocov start
    free(buffer); UNPROTECT(2); // data, col_names
    for(int i = 0; i < n_cols; i++) { H5Tclose(ft_members[i]); H5Tclose(mt_members[i]); }
    H5Tclose(file_type_id); H5Tclose(mem_type_id); H5Sclose(space_id);
    if (is_attribute) { return errmsg_1("Failed to create compound attribute '%s'", obj_name); } 
    else              { return errmsg_1("Failed to create compound dataset '%s'", obj_name);   }
  } // # nocov end
  
  /* --- 5. Write Data and Clean Up --- */
  herr_t status = write_buffer_to_object(obj_id, mem_type_id, buffer);
  
  /* Attach Row Names as Dimension Scale (if Dataset) */
  if (!is_attribute && status >= 0) {
      SEXP row_names = getAttrib(data, R_RowNamesSymbol);
      if (row_names != R_NilValue && TYPEOF(row_names) == STRSXP) {
          char scale_name[1024];
          snprintf(scale_name, sizeof(scale_name), "%s_rownames", obj_name);
          write_single_scale(loc_id, obj_id, scale_name, row_names, 0);
      }
  }

  /* A dataset's cached chunks are filtered and written on close; see
   * C_h5_write_dataset(). */
  if (is_attribute) { H5Aclose(obj_id); }
  else if (H5Dclose(obj_id) < 0) {
    delete_object(loc_id, obj_name);
    if (status >= 0) status = -1;
  }

  free(buffer); UNPROTECT(2); // data, col_names
  for(int i = 0; i < n_cols; i++) { H5Tclose(ft_members[i]); H5Tclose(mt_members[i]); }
  H5Tclose(file_type_id); H5Tclose(mem_type_id); H5Sclose(space_id);
  
  if (status < 0) {
    if (is_attribute) { return errmsg_1("Failed to write compound attribute '%s'", obj_name); } // # nocov
    else              { return errmsg_1("Failed to write compound dataset '%s'", obj_name);   } // # nocov
  }
  
  return R_NilValue;
}
