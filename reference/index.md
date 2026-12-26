# Package index

## Object-Oriented Interface

Create a file handle for a convenient, object-oriented workflow.

- [`h5_open()`](https://cmmr.github.io/h5lite/reference/h5_open.md) :
  Create an HDF5 File Handle

## Read & Write

Functions for reading and writing datasets, attributes, and nested
lists.

- [`h5_read()`](https://cmmr.github.io/h5lite/reference/h5_read.md) :
  Read an HDF5 Object or Attribute
- [`h5_write()`](https://cmmr.github.io/h5lite/reference/h5_write.md) :
  Write an R Object to HDF5

## Inspection & Discovery

Functions for exploring the contents and properties of an HDF5 file.

- [`h5_attr_names()`](https://cmmr.github.io/h5lite/reference/h5_attr_names.md)
  : List HDF5 Attributes
- [`h5_class()`](https://cmmr.github.io/h5lite/reference/h5_class.md) :
  Get R Class of an HDF5 Object or Attribute
- [`h5_dim()`](https://cmmr.github.io/h5lite/reference/h5_dim.md) : Get
  Dimensions of an HDF5 Object or Attribute
- [`h5_exists()`](https://cmmr.github.io/h5lite/reference/h5_exists.md)
  : Check if an HDF5 File, Object, or Attribute Exists
- [`h5_external()`](https://cmmr.github.io/h5lite/reference/h5_external.md)
  : Find What an HDF5 File Takes From Other Files
- [`h5_inspect()`](https://cmmr.github.io/h5lite/reference/h5_inspect.md)
  : Inspect HDF5 Dataset Creation Properties
- [`h5_is_dataset()`](https://cmmr.github.io/h5lite/reference/h5_is_dataset.md)
  : Check if an HDF5 Object is a Dataset
- [`h5_is_group()`](https://cmmr.github.io/h5lite/reference/h5_is_group.md)
  : Check if an HDF5 Object is a Group
- [`h5_length()`](https://cmmr.github.io/h5lite/reference/h5_length.md)
  : Get the Total Length of an HDF5 Object or Attribute
- [`h5_ls()`](https://cmmr.github.io/h5lite/reference/h5_ls.md) : List
  HDF5 Objects
- [`h5_names()`](https://cmmr.github.io/h5lite/reference/h5_names.md) :
  Get Names of an HDF5 Object
- [`h5_str()`](https://cmmr.github.io/h5lite/reference/h5_str.md) :
  Display the Structure of an HDF5 Object
- [`h5_typeof()`](https://cmmr.github.io/h5lite/reference/h5_typeof.md)
  : Get HDF5 Storage Type of an Object or Attribute

## Object Management

Functions for creating and deleting groups, datasets, and attributes.

- [`h5_create_file()`](https://cmmr.github.io/h5lite/reference/h5_create_file.md)
  : Create an HDF5 File
- [`h5_create_group()`](https://cmmr.github.io/h5lite/reference/h5_create_group.md)
  : Create an HDF5 Group
- [`h5_delete()`](https://cmmr.github.io/h5lite/reference/h5_delete.md)
  : Delete an HDF5 Object or Attribute
- [`h5_move()`](https://cmmr.github.io/h5lite/reference/h5_move.md) :
  Move or Rename an HDF5 Object

## Compression & Configuration

Functions for configuring HDF5 filter pipelines and compression.

- [`h5_compression()`](https://cmmr.github.io/h5lite/reference/h5_compression.md)
  : Define HDF5 Compression and Filter Settings
- [`h5_threads()`](https://cmmr.github.io/h5lite/reference/h5_threads.md)
  : Set the Number of Threads
