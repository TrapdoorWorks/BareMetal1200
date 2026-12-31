# isotest

Tests `h6/iso_h6.c`, the reader of CD images for `CD0:`, on a PC: names in ISO 9660, Joliet and Rock Ridge, folders,
dates, reading, images that are cut off, and images with bytes changed at random. `disc.h` makes the images; `dirtest`
uses it too, for the volume itself and for changing discs.

    isotest/run.sh [output folder [a real .iso to read through]]
