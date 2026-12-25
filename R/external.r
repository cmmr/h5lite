#' Find What an HDF5 File Takes From Other Files
#'
#' An HDF5 file can name other files, by any path, as the place of some of its
#' contents. `h5lite` doesn't open those, unless told to. This function lists
#' them, without opening any.
#'
#' @section References to other files:
#' HDF5 has these ways to refer to another file:
#'
#' * **External link:** a member of a group that is an object in another HDF5 file.
#' * **External storage:** a dataset whose values are bytes of other files, of any
#'   format.
#' * **Virtual dataset:** a dataset assembled from datasets in other HDF5 files.
#' * **User-defined link:** a link that only the software that made it can follow.
#'
#' HDF5 itself follows them without a word, with the permissions of the R
#' process. A file from someone you don't trust could then show them, or have you
#' publish, any file that R can read, such as `/etc/passwd` or another user's
#' data.
#'
#' `h5lite` therefore treats them like this:
#'
#' * [h5_read()] fails for a dataset with external storage, for a virtual dataset,
#'   for an external link, and for a group with any of these in it.
#' * Every function fails for a path that leads through an external link, except
#'   that [h5_exists()], [h5_is_group()] and [h5_is_dataset()] return `FALSE`.
#' * [h5_dim()], [h5_length()] and [h5_inspect()] fail for a virtual dataset, as its
#'   size can depend on the other files. They work with external storage.
#' * [h5_str()] shows where an external link or a virtual dataset leads.
#'   [h5_ls()] includes external links with `recursive = FALSE`. As with soft
#'   links, it doesn't with `recursive = TRUE`.
#' * [h5_delete()], [h5_move()] and [h5_write()] can remove, rename and replace an
#'   external link, but never change the file it leads to.
#'
#' A virtual dataset is allowed if all of its sources are ordinary datasets of the
#' same file. It isn't if one of them is itself virtual, or has a `%` in its name,
#' which can stand for any number of datasets.
#'
#' These failures are errors of class `h5lite_external_error`, whose `external`
#' field is a data frame like the one `h5_external()` returns, with one row.
#'
#' @section Following them:
#' To let HDF5 open other files, for files that you trust, set the
#' `h5lite.external` option to `TRUE`:
#'
#' ```r
#' options(h5lite.external = TRUE)
#' ```
#'
#' It applies to every function except `h5_external()`, starting with the next
#' call.
#'
#' @section Plugins:
#' HDF5 can load compression filters that `h5lite` doesn't have from the
#' directories in the `HDF5_PLUGIN_PATH` environment variable, or else a default
#' one. A file decides when: a dataset with an unknown filter, and even a file that
#' isn't HDF5, has it load every library it finds there. So `h5lite` only allows it
#' if the `h5lite.plugins` option is `TRUE`. Set `HDF5_PLUGIN_PATH` before loading
#' `h5lite`.
#'
#' Files are always read as single files on disk: `h5lite` disregards the
#' `HDF5_DRIVER` and `HDF5_VOL_CONNECTOR` environment variables.
#'
#' @param file The path to the HDF5 file.
#' @param name The group or dataset to look at, with everything in it. Defaults to
#'   the whole file (`"/"`).
#' @return A data frame with a row for each reference, and none if `name` is
#'   entirely in `file`. The strings in it are the file's, so treat them as such.
#'   Its columns are:
#'   \describe{
#'     \item{`name`}{The path of the link or dataset. Also that of a dataset whose
#'       names (a dimension scale) are elsewhere.}
#'     \item{`type`}{`"external link"`, `"external storage"`, `"virtual dataset"`, or
#'       `"user-defined link"`.}
#'     \item{`file`}{The file referred to, as `file` names it. `"."` for a virtual
#'       dataset that isn't allowed for a source in `file` itself. `NA` for a
#'       user-defined link.}
#'     \item{`object`}{The path in that file. `NA` for external storage and
#'       user-defined links.}
#'   }
#'
#'   It is an error if part of the file can't be examined, as what is there might
#'   refer to anything.
#' @seealso [h5_str()], [h5_inspect()]
#' @export
#' @examples
#' file <- tempfile(fileext = ".h5")
#' h5_write(1:10, file, "ints")
#'
#' # A file that h5lite wrote never refers to others
#' h5_external(file)
#'
#' # Refuse files that do
#' if (nrow(h5_external(file)) > 0) stop("Please upload a self-contained file.")
#'
#' # Or handle the error from reading one
#' tryCatch(
#'   expr = h5_read(file, "ints"),
#'   h5lite_external_error = function (e) e$external )
#'
#' unlink(file)
h5_external <- function (file, name = "/") {
  file <- validate_strings(file, name)
  if (!file.exists(file)) stop("File '", file, "' does not exist.", call. = FALSE)

  places <- h5_call(.Call("C_h5_external", file, abs_h5_path(name), PACKAGE = "h5lite"))
  external_df(places)
}


#' @noRd
#' @keywords internal
#' @param x The columns, or for one row, their values.
external_df <- function (x) {
  names(x) <- c("name", "type", "file", "object")
  as.data.frame(as.list(x), stringsAsFactors = FALSE)
}


#' The error for something that is in another file
#' @noRd
#' @keywords internal
#' @param refused What C_h5_refused() returned.
external_error <- function (refused) {

  external <- external_df(refused)

  # These strings are the file's. Escape what isn't printable, and don't let them
  # crowd out the message.
  show <- function (x) {
    x <- encodeString(x)
    if (nchar(x, "bytes") > 200) x <- paste0(substr(x, 1, 200), "...")
    paste0("'", x, "'")
  }

  what <- switch(
    external$type,
    "external storage"  = "is a dataset with values stored in another file",
    "virtual dataset"   = "is a virtual dataset, with values from another file or dataset",
    "external link"     = "is a link to another file",
    "user-defined link" = "is a user-defined link")

  msg <- paste(show(external$name), what)
  if (!is.na(external$file))
    msg <- paste0(msg, ": ", show(external$file), if (!is.na(external$object)) paste0(", ", show(external$object)))
  msg <- paste0(msg, ".\nh5lite doesn't open other files on a file's behalf. See ?h5_external.")

  structure(
    class = c("h5lite_external_error", "error", "condition"),
    list(message = msg, call = NULL, external = external) )
}
