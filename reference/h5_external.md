# Find What an HDF5 File Takes From Other Files

An HDF5 file can name other files, by any path, as the place of some of
its contents. `h5lite` doesn't open those, unless told to. This function
lists them, without opening any.

## Usage

``` r
h5_external(file, name = "/")
```

## Arguments

- file:

  The path to the HDF5 file.

- name:

  The group or dataset to look at, with everything in it. Defaults to
  the whole file (`"/"`).

## Value

A data frame with a row for each reference, and none if `name` is
entirely in `file`. The strings in it are the file's, so treat them as
such. Its columns are:

- `name`:

  The path of the link or dataset. Also that of a dataset whose names (a
  dimension scale) are elsewhere.

- `type`:

  `"external link"`, `"external storage"`, `"virtual dataset"`, or
  `"user-defined link"`.

- `file`:

  The file referred to, as `file` names it. `"."` for a virtual dataset
  that isn't allowed for a source in `file` itself. `NA` for a
  user-defined link.

- `object`:

  The path in that file. `NA` for external storage and user-defined
  links.

It is an error if part of the file can't be examined, as what is there
might refer to anything.

## References to other files

HDF5 has these ways to refer to another file:

- **External link:** a member of a group that is an object in another
  HDF5 file.

- **External storage:** a dataset whose values are bytes of other files,
  of any format.

- **Virtual dataset:** a dataset assembled from datasets in other HDF5
  files.

- **User-defined link:** a link that only the software that made it can
  follow.

HDF5 itself follows them without a word, with the permissions of the R
process. A file from someone you don't trust could then show them, or
have you publish, any file that R can read, such as `/etc/passwd` or
another user's data.

`h5lite` therefore treats them like this:

- [`h5_read()`](https://cmmr.github.io/h5lite/reference/h5_read.md)
  fails for a dataset with external storage, for a virtual dataset, for
  an external link, and for a group with any of these in it.

- Every function fails for a path that leads through an external link,
  except that
  [`h5_exists()`](https://cmmr.github.io/h5lite/reference/h5_exists.md),
  [`h5_is_group()`](https://cmmr.github.io/h5lite/reference/h5_is_group.md)
  and
  [`h5_is_dataset()`](https://cmmr.github.io/h5lite/reference/h5_is_dataset.md)
  return `FALSE`.

- [`h5_dim()`](https://cmmr.github.io/h5lite/reference/h5_dim.md),
  [`h5_length()`](https://cmmr.github.io/h5lite/reference/h5_length.md)
  and
  [`h5_inspect()`](https://cmmr.github.io/h5lite/reference/h5_inspect.md)
  fail for a virtual dataset, as its size can depend on the other files.
  They work with external storage.

- [`h5_str()`](https://cmmr.github.io/h5lite/reference/h5_str.md) shows
  where an external link or a virtual dataset leads.
  [`h5_ls()`](https://cmmr.github.io/h5lite/reference/h5_ls.md) includes
  external links with `recursive = FALSE`. As with soft links, it
  doesn't with `recursive = TRUE`.

- [`h5_delete()`](https://cmmr.github.io/h5lite/reference/h5_delete.md),
  [`h5_move()`](https://cmmr.github.io/h5lite/reference/h5_move.md) and
  [`h5_write()`](https://cmmr.github.io/h5lite/reference/h5_write.md)
  can remove, rename and replace an external link, but never change the
  file it leads to.

A virtual dataset is allowed if all of its sources are ordinary datasets
of the same file. It isn't if one of them is itself virtual, or has a
`%` in its name, which can stand for any number of datasets.

These failures are errors of class `h5lite_external_error`, whose
`external` field is a data frame like the one `h5_external()` returns,
with one row.

## Following them

To let HDF5 open other files, for files that you trust, set the
`h5lite.external` option to `TRUE`:

    options(h5lite.external = TRUE)

It applies to every function except `h5_external()`, starting with the
next call.

## Plugins

HDF5 can load compression filters that `h5lite` doesn't have from the
directories in the `HDF5_PLUGIN_PATH` environment variable, or else a
default one. A file decides when: a dataset with an unknown filter, and
even a file that isn't HDF5, has it load every library it finds there.
So `h5lite` only allows it if the `h5lite.plugins` option is `TRUE`. Set
`HDF5_PLUGIN_PATH` before loading `h5lite`.

Files are always read as single files on disk: `h5lite` disregards the
`HDF5_DRIVER` and `HDF5_VOL_CONNECTOR` environment variables.

## See also

[`h5_str()`](https://cmmr.github.io/h5lite/reference/h5_str.md),
[`h5_inspect()`](https://cmmr.github.io/h5lite/reference/h5_inspect.md)

## Examples

``` r
file <- tempfile(fileext = ".h5")
h5_write(1:10, file, "ints")

# A file that h5lite wrote never refers to others
h5_external(file)
#> [1] name   type   file   object
#> <0 rows> (or 0-length row.names)

# Refuse files that do
if (nrow(h5_external(file)) > 0) stop("Please upload a self-contained file.")

# Or handle the error from reading one
tryCatch(
  expr = h5_read(file, "ints"),
  h5lite_external_error = function (e) e$external )
#>  [1]  1  2  3  4  5  6  7  8  9 10

unlink(file)
```
