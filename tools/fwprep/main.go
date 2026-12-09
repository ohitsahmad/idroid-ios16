// fwprep prepares the iOS firmware for iDroid where it runs: from the IPSW's members the
// app downloaded (app/src/.../FirmwareDownload.java) to the root ikernel boots.
//
//	fwprep install -firmware DIR -root DIR -ikernel PATH   all of it (what the app runs)
//	fwprep ls IMAGE.aea [PATH]                               a directory of an image
//
// Progress goes to stdout, one line at a time, for the app to show:
//
//	step NAME          a step begins
//	progress N TOTAL   how far it is, in the step's own units
package main

import (
	"fmt"
	"os"
)

func main() {
	if len(os.Args) < 2 {
		usage()
	}
	var err error
	switch os.Args[1] {
	case "install":
		err = install(os.Args[2:])
	case "ls":
		err = ls(os.Args[2:])
	case "extract":
		err = extractCmd(os.Args[2:])
	case "cache":
		err = cacheCmd(os.Args[2:])
	case "registry":
		err = registryCmd(os.Args[2:])
	case "decrypt":
		err = decryptCmd(os.Args[2:])
	default:
		usage()
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "fwprep:", err)
		fmt.Println("error", err)
		os.Exit(1)
	}
}

func usage() {
	fmt.Fprintln(os.Stderr, `usage: fwprep install -firmware DIR -root DIR -ikernel PATH
       fwprep ls IMAGE [PATH]
       fwprep extract IMAGE DEST [PATH]
       fwprep decrypt IMAGE.aea OUT
       fwprep cache DIR
       fwprep registry DEVICETREE OUT.bin`)
	os.Exit(2)
}
