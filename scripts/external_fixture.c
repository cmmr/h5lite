/*
 * Generates tests/tinytests/files/external-*.h5: files that take their data
 * from other files, in every way HDF5 has for that, used by test-external.r.
 * And external-hostile.h5, which has what a file made to do harm might.
 * h5lite itself can't write any of these.
 *
 * Nothing they name is here: the tests make canary.txt, canary2.txt and
 * canary.h5 in a temporary directory, and copy these files next to them.
 *
 * Build and run from the package root (Rtools gcc on Windows):
 *   gcc scripts/external_fixture.c -o external_fixture \
 *     $(Rscript -e 'cat(hdf5lib::c_flags())') $(Rscript -e 'cat(hdf5lib::ld_flags())') \
 *     $(R CMD config --ldflags)
 *   ./external_fixture tests/tinytests/files    # R's bin/x64 must be on PATH
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "hdf5.h"
#include "hdf5_hl.h"

#define D H5P_DEFAULT
#define UD_CLASS 100

static hid_t lcpl; /* Creates missing parent groups */

static hid_t ud_traverse(const char *n, hid_t g, const void *u, size_t s, hid_t l, hid_t x) { return -1; }
static const H5L_class_t ud_class = {
  H5L_LINK_CLASS_T_VERS, UD_CLASS, "test", NULL, NULL, NULL, ud_traverse, NULL, NULL };

static void ints(hid_t f, const char *name, int first) {
  int v[4]; for (int i = 0; i < 4; i++) v[i] = first + i;
  hsize_t n = 4;
  hid_t sp = H5Screate_simple(1, &n, NULL);
  hid_t ds = H5Dcreate2(f, name, H5T_STD_I32LE, sp, lcpl, D, D);
  H5Dwrite(ds, H5T_NATIVE_INT, H5S_ALL, H5S_ALL, D, v);
  H5LTset_attribute_string(f, name, "note", "in this file");
  H5Dclose(ds); H5Sclose(sp);
}

/* A dataset of `n` items of `type`, stored `size` bytes from `offset` of `file` */
static void stored(hid_t f, const char *name, hid_t type, hsize_t n, const char *file, off_t offset, hsize_t size) {
  hid_t pl = H5Pcreate(H5P_DATASET_CREATE), sp = H5Screate_simple(1, &n, NULL);
  H5Pset_external(pl, file, offset, size);
  hid_t ds = H5Dcreate2(f, name, type, sp, lcpl, pl, D);
  H5LTset_attribute_string(f, name, "note", "in this file");
  H5Dclose(ds); H5Pclose(pl); H5Sclose(sp);
}

/* A virtual dataset of 4 integers, all from one source */
static void virt(hid_t f, const char *name, const char *file, const char *dset) {
  hsize_t n = 4;
  hid_t pl = H5Pcreate(H5P_DATASET_CREATE), sp = H5Screate_simple(1, &n, NULL);
  H5Pset_virtual(pl, sp, file, dset, sp);
  hid_t ds = H5Dcreate2(f, name, H5T_STD_I32LE, sp, lcpl, pl, D);
  H5Dclose(ds); H5Pclose(pl); H5Sclose(sp);
}

/* One with an unlimited extent: 4 integers from each source `%b` counts up to */
static void virt_printf(hid_t f, const char *name, const char *file, const char *dset) {
  hsize_t n = 4, max = H5S_UNLIMITED, start = 0, count = H5S_UNLIMITED;
  hid_t pl = H5Pcreate(H5P_DATASET_CREATE);
  hid_t sp = H5Screate_simple(1, &n, &max), src = H5Screate_simple(1, &n, NULL);
  H5Sselect_hyperslab(sp, H5S_SELECT_SET, &start, &n, &count, &n);
  H5Pset_virtual(pl, sp, file, dset, src);
  H5Sselect_all(sp);
  hid_t ds = H5Dcreate2(f, name, H5T_STD_I32LE, sp, lcpl, pl, D);
  H5Dclose(ds); H5Pclose(pl); H5Sclose(sp); H5Sclose(src);
}

/* `name`, with labels in the string dataset `scale` */
static void labelled(hid_t f, const char *name, const char *scale) {
  ints(f, name, 1);
  hid_t ds = H5Dopen2(f, name, D), sc = H5Dopen2(f, scale, D);
  if (H5DSis_scale(sc) <= 0) H5DSset_scale(sc, NULL);
  H5DSattach_scale(ds, sc, 0);
  H5Dclose(sc); H5Dclose(ds);
}

static void make(const char *path, H5F_libver_t low, H5F_libver_t high, int superblock1) {
  hid_t fapl = H5Pcreate(H5P_FILE_ACCESS), fcpl = H5Pcreate(H5P_FILE_CREATE);
  H5Pset_libver_bounds(fapl, low, high);
  if (superblock1) H5Pset_istore_k(fcpl, 64); /* Only version 1 can record it */
  hid_t f = H5Fcreate(path, H5F_ACC_TRUNC, fcpl, fapl);
  hid_t s8 = H5Tcopy(H5T_C_S1); H5Tset_size(s8, 8);

  /* Ordinary objects, which must stay readable */
  ints(f, "/ok/ints", 1);
  H5Lcreate_soft("/ok/ints", f, "/ok/soft", D, D);
  H5Lcreate_hard(f, "/ok/ints", f, "/ok/hard", D, D);
  H5Lcreate_soft("/ok/nothing", f, "/ok/dangling", D, D);

  /* 1. External storage */
  stored(f, "/storage", s8, 2, "canary.txt", 0, 16);
  { /* Pieces of several files */
    hsize_t n = 3;
    hid_t pl = H5Pcreate(H5P_DATASET_CREATE), sp = H5Screate_simple(1, &n, NULL);
    H5Pset_external(pl, "canary.txt",  8, 8);
    H5Pset_external(pl, "canary2.txt", 0, 8);
    H5Pset_external(pl, "canary.txt",  0, H5F_UNLIMITED);
    H5Dclose(H5Dcreate2(f, "/storages/deep/several", s8, sp, lcpl, pl, D));
    H5Pclose(pl); H5Sclose(sp);
  }
  stored(f, "/storages/bytes",    H5T_STD_U8LE,  16, "canary.txt", 0, 16);
  stored(f, "/storages/up",       s8, 2, "../d/canary.txt",   0, 16);
  stored(f, "/storages/origin",   s8, 2, "${ORIGIN}/canary.txt",   0, 16);
  stored(f, "/storages/absolute", s8, 1, "/etc/hostname",          0, H5F_UNLIMITED);
  stored(f, "/storages/environ",  s8, 2, "/proc/self/environ",     0, H5F_UNLIMITED);
  { /* A data frame */
    hid_t t = H5Tcreate(H5T_COMPOUND, 8);
    H5Tinsert(t, "a", 0, H5T_STD_I32LE); H5Tinsert(t, "b", 4, H5T_STD_I32LE);
    stored(f, "/storages/frame", t, 2, "canary.txt", 0, 16);
    H5Tclose(t);
  }
  H5Lcreate_soft("/storages/deep/several", f, "/storages/soft", D, D);
  H5Lcreate_soft("/storages",              f, "/soft_storages", D, D);

  /* 2. External links */
  char *name = (char *)malloc(5001); memset(name, 'n', 5000); name[5000] = '\0';
  H5Lcreate_external("canary.h5", "/secret", f, "/link",             D,    D);
  H5Lcreate_external("canary.h5", "/secret", f, "/links/dataset",    lcpl, D);
  H5Lcreate_external("canary.h5", "/group",  f, "/links/group",      lcpl, D);
  H5Lcreate_external("canary.h5", "/",       f, "/links/root",       lcpl, D);
  H5Lcreate_external("external-chain.h5", "/next", f, "/links/chain", lcpl, D);
  H5Lcreate_external("../d/canary.h5", "/secret", f, "/links/up", lcpl, D);
  H5Lcreate_external("${ORIGIN}/canary.h5", "/secret", f, "/links/origin", lcpl, D);
  H5Lcreate_external("/etc/hostname",      "/x", f, "/links/absolute", lcpl, D);
  H5Lcreate_external("/proc/self/environ", "/x", f, "/links/environ",  lcpl, D);
  H5Lcreate_external("canar\xC3\xBF.h5", "/secret", f, "/links/utf8",  lcpl, D);
  H5Lcreate_external("%s%n%s {x} canary.h5", "/%s%n", f, "/links/%s%n{x}", lcpl, D);
  H5Lcreate_external(name,        "/secret", f, "/links/long",       lcpl, D);
  H5Lcreate_soft("/links/dataset", f, "/links/soft", D, D);
  H5Lcreate_soft("/links/group",   f, "/soft_group", D, D);
  for (int i = 0; i < 40; i++) { /* Too many to stay in the group's own header */
    char path[32]; snprintf(path, sizeof(path), "/dense/link%02d", i);
    if (i == 20) H5Lcreate_external("canary.h5", "/secret", f, path, lcpl, D);
    else         H5Lcreate_hard(f, "/ok/ints", f, path, lcpl, D);
  }
  H5Lcreate_ud(f, "/user", UD_CLASS, "canary.h5", 10, D, D);

  /* 3. Virtual datasets */
  virt(f, "/virtual", "canary.h5", "/secret");
  virt(f, "/virtuals/environ",  "/proc/self/environ", "/x");
  virt(f, "/virtuals/missing",  ".", "/nowhere");        /* All fill values */
  virt(f, "/virtuals/same",     ".", "/ok/ints");        /* The one kind that is safe */
  virt(f, "/virtuals/to_storage",    ".", "/storages/bytes16");
  virt(f, "/virtuals/through_link",  ".", "/links/dataset");
  virt(f, "/virtuals/through_group", ".", "/soft_group/data");
  virt(f, "/virtuals/nested",   ".", "/virtual");
  virt(f, "/virtuals/itself",   ".", "/virtuals/itself");
  virt_printf(f, "/virtuals/printf",      "canary%b.h5", "/secret");
  virt_printf(f, "/virtuals/printf_same", ".", "/dense/link%b");
  stored(f, "/storages/bytes16", H5T_STD_I32LE, 4, "canary.txt", 0, 16);

  /* Reached by the reference a dataset has to its labels, not by a name */
  stored(f, "/scales/storage", s8, 4, "canary.txt", 0, 32);
  labelled(f, "/scales/labelled", "/scales/storage");
  { /* ... which nothing else has: the labels have no name */
    stored(f, "/scales/unnamed", s8, 4, "canary.txt", 0, 32);
    labelled(f, "/scales/labelled2", "/scales/unnamed");
    hid_t ds = H5Dopen2(f, "/scales/unnamed", D);
    H5Oincr_refcount(ds); /* So that it stays in the file */
    H5Dclose(ds);
    H5Ldelete(f, "/scales/unnamed", D);
  }

  free(name);
  H5Tclose(s8); H5Fclose(f); H5Pclose(fapl); H5Pclose(fcpl);
}

/* An attribute of `n` integers or strings, where HDF5 expects something else */
static void odd_attr(hid_t f, const char *obj, const char *attr, size_t strings, hsize_t n) {
  hid_t sp = H5Screate_simple(1, &n, NULL), t = H5Tcopy(strings ? H5T_C_S1 : H5T_STD_I64LE);
  if (strings) H5Tset_size(t, strings);
  hid_t at = H5Acreate_by_name(f, obj, attr, t, sp, D, D, D);
  if (strings && strings != H5T_VARIABLE) {
    char *v = (char *)malloc((size_t)n * strings); memset(v, 'x', (size_t)n * strings);
    H5Awrite(at, t, v); free(v);
  } else if (strings) {
    const char **v = (const char **)malloc((size_t)n * sizeof(char *));
    for (hsize_t i = 0; i < n; i++) v[i] = "DIMENSION_SCALE";
    H5Awrite(at, t, v); free(v);
  } else {
    int64_t *v = (int64_t *)malloc((size_t)n * 8);
    for (hsize_t i = 0; i < n; i++) v[i] = 0x4141414141414141;
    H5Awrite(at, H5T_NATIVE_INT64, v); free(v);
  }
  H5Aclose(at); H5Tclose(t); H5Sclose(sp);
}

/* Refers to nothing outside, but isn't made as HDF5 would make it */
static void hostile(const char *path) {
  hid_t fapl = H5Pcreate(H5P_FILE_ACCESS);
  H5Pset_libver_bounds(fapl, H5F_LIBVER_LATEST, H5F_LIBVER_LATEST);
  hid_t f = H5Fcreate(path, H5F_ACC_TRUNC, D, fapl);
  char name[32], in[64];

  /* HDF5's dimension scale functions read each of these into a buffer that is
   * too small, or as pointers */
  ints(f, "/scale/strings", 1); odd_attr(f, "/scale/strings", "CLASS", H5T_VARIABLE, 100);
  ints(f, "/scale/fixed",   1); odd_attr(f, "/scale/fixed",   "CLASS", 16, 100);
  ints(f, "/scale/long",    1); odd_attr(f, "/scale/long",    "DIMENSION_LIST", 0, 200);
  ints(f, "/scale/ints",    1); odd_attr(f, "/scale/ints",    "DIMENSION_LIST", 0, 2);
  ints(f, "/scale/refs",    1); odd_attr(f, "/scale/refs",    "REFERENCE_LIST", 0, 200);

  /* Groups in themselves, by soft and by hard links */
  ints(f, "/soft/data", 1); H5Lcreate_soft("/soft", f, "/soft/self", D, D);
  ints(f, "/hard/data", 1); H5Lcreate_hard(f, "/hard", f, "/hard/self", D, D);
  H5Lcreate_hard(f, "/", f, "/top", D, D);
  H5Lcreate_soft("/loop2", f, "/loop1", D, D);
  H5Lcreate_soft("/loop1", f, "/loop2", D, D);

  /* 40 groups with 2^40 paths through them, to one external link */
  H5Gclose(H5Gcreate2(f, "/twice0", D, D, D));
  H5Lcreate_external("canary.h5", "/secret", f, "/twice0/link", D, D);
  for (int i = 1; i <= 40; i++) {
    snprintf(name, sizeof(name), "/twice%d", i);
    H5Gclose(H5Gcreate2(f, name, D, D, D));
    snprintf(in, sizeof(in), "/twice%d", i - 1);
    H5Lcreate_hard(f, in, H5Gopen2(f, name, D), "a", D, D);
    H5Lcreate_hard(f, in, H5Gopen2(f, name, D), "b", D, D);
    H5Ldelete(f, in, D);
  }

  /* More values than there can be */
  hsize_t dims[2] = {(hsize_t)1 << 32, (hsize_t)1 << 32}, chunk[2] = {1024, 1024};
  hid_t sp = H5Screate_simple(2, dims, NULL), pl = H5Pcreate(H5P_DATASET_CREATE);
  H5Pset_chunk(pl, 2, chunk);
  H5Dclose(H5Dcreate2(f, "/huge", H5T_STD_I32LE, sp, D, pl, D));

  /* A chunk compressed with SZ3, which h5lite doesn't have: HDF5 looks for a
   * plugin when it is read */
  hsize_t n = 4, at = 0;
  char    bytes[16] = "not really";
  sp = H5Screate_simple(1, &n, NULL); pl = H5Pcreate(H5P_DATASET_CREATE);
  H5Pset_chunk(pl, 1, &n);
  H5Pset_filter(pl, 32024, H5Z_FLAG_OPTIONAL, 0, NULL);
  hid_t ds = H5Dcreate2(f, "/filtered", H5T_STD_I32LE, sp, D, pl, D);
  H5Dwrite_chunk(ds, D, 0, &at, sizeof(bytes), bytes);
  H5Dclose(ds);

  H5Fclose(f);
}

int main(int argc, char **argv) {
  if (argc < 2) return 1;
  char path[4096];
  lcpl = H5Pcreate(H5P_LINK_CREATE);
  H5Pset_create_intermediate_group(lcpl, 1);
  H5Pset_char_encoding(lcpl, H5T_CSET_UTF8);
  H5Lregister(&ud_class);

  /* One for each version of the superblock */
  snprintf(path, sizeof(path), "%s/external-0.h5", argv[1]);
  make(path, H5F_LIBVER_EARLIEST, H5F_LIBVER_LATEST, 0);
  snprintf(path, sizeof(path), "%s/external-1.h5", argv[1]);
  make(path, H5F_LIBVER_EARLIEST, H5F_LIBVER_LATEST, 1);
  snprintf(path, sizeof(path), "%s/external-2.h5", argv[1]);
  make(path, H5F_LIBVER_V18, H5F_LIBVER_LATEST, 0);
  snprintf(path, sizeof(path), "%s/external-3.h5", argv[1]);
  make(path, H5F_LIBVER_LATEST, H5F_LIBVER_LATEST, 0);

  snprintf(path, sizeof(path), "%s/external-hostile.h5", argv[1]);
  hostile(path);

  /* What /links/chain leads to: a link on to the canary */
  snprintf(path, sizeof(path), "%s/external-chain.h5", argv[1]);
  hid_t f = H5Fcreate(path, H5F_ACC_TRUNC, D, D);
  H5Lcreate_external("canary.h5", "/secret", f, "/next", D, D);
  H5Fclose(f);
  return 0;
}
