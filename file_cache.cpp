#include "file_cache.h"

#include <sys/stat.h> // open, fstat
#include <fcntl.h>    // open, fstat
#include <iostream>   // cerr, endl
#include <unistd.h>   // sysconf, close, fstat
#include <sys/mman.h> // mmap, mumap, msync
#include <stdio.h>    // fprintf
#include <string.h>   // memcpy
#include <strings.h>  // bzero

FileCache::FileCache( ) {
  init( DEFAULT_FILENAME, DEFAULT_NLINES ); // test.txt and 10 cache lines
}

FileCache::FileCache( string filename, int nLines ) {
  // receives a file name to open and defines # cache lines.
  init( ( filename.empty( ) ) ? "file" : filename, ( nLines <= 0 ) ? DEFAULT_NLINES : nLines );
}

FileCache::~FileCache( ) {
  flush( );
  delete entries;
  if ( fd > 2 )
    close( fd );
}

void FileCache::init( string filename, int nLines ) {
  // open a given file in a read/write mode. if it doesn't exist, create a file.
  this->filename = filename.c_str( );
  fd = open( this->filename, O_RDWR | O_CREAT, (mode_t)0600 );
  if ( fd == -1) {
    cerr << filename << ": openning failed" << endl;
    exit( -1 );
  }

  // instantiate an entry object that serves as cache attributes
  this->nLines = nLines;
  entries = new Entry[nLines];
  victim = nLines - 1;
  page_len = sysconf( _SC_PAGESIZE ); // compute a memory page size.
  cerr << "page length: " << page_len << endl;

  struct stat file_info;
  if ( fstat( fd, &file_info ) == -1 ) {
    cerr << filename << ": error calling fstat" << endl;
    exit( -1 );
  }
  file_len = file_info.st_size; // detect the given file's size.
  cerr << "file length: " << file_len << endl;

  // now create a disk cache
  lines = new char *[nLines];
  for ( int i = 0; i < nLines; i++ )
    lines[i] = NULL;  
}

int FileCache::findFreeEntry( ) {
  // scan entries[] from top to down to search for an available entry.
  for(int i = 0; i < nLines; i++) {
    if(entries[i].pNumber == -1) {  // if entry is free
      return i;
    }
  }
  return -1;
}

int FileCache::nextVictim( ) {
  // Use the second-chance algorithm
  while(true) {
    if(victim >= nLines) {  // if we go out of bounds - reset/loop
      victim = 0;
    }
    if(entries[victim].reference == false) {  // if entry has not been referenced recently
      int value = victim; // return this location to be overwritten
      victim++; //  move victim to next location in buffer to start search there next time
      return value;
    }
    else {  // if entry has been referenced recently
      entries[victim].reference = false;  // give it 2nd chance
      victim++; // move on to next
    }
  }
  return -1;
}

void FileCache::writeBack( int victimEntry ) {

  if(entries[victimEntry].dirty == true) {  // if page was written to
    // to write back to the file make sure to call
    msync( lines[victimEntry], page_len, MS_SYNC );  
  }
  // regardless of cleanness, to reuse the same address, release this page with
  munmap( lines[victimEntry], page_len );

  // mark entry as available
  entries[victimEntry].dirty = false;
  entries[victimEntry].reference = false;
  entries[victimEntry].pNumber = -1;
}

void FileCache::sync( ) {
  for ( int i = 0; i < nLines; i++ )
    writeBack( i );
}

void FileCache::flush( ) {
  for ( int i = 0; i < nLines; i++ ) {
    writeBack( i );

    // removed, just reset entry data in the writeback function
    /*entries[i].reference = false;
    entries[i].pNumber = -1;*/

    if ( lines[i] != NULL ) {
      if ( munmap( lines[i], page_len ) == -1 )
	      fprintf( stderr, "%x: munmap failed\n", lines[i] );
    }
  }    
}

int FileCache::getNPages( ) {
  // return the total number of pages that fit a given file
  return file_len / page_len;
}

char *FileCache::readPage( int pNumber ) {
  // check pNumber is within the file length
  if(pNumber < 0 || pNumber >= getNPages()) {
    return  nullptr;
  }

  // locate a valid page -- check if it's in cache
  for(int i = 0; i < nLines; i++) {
    if(entries[i].pNumber == pNumber) { // if page is in cache
      entries[i].reference = true;
      return lines[i];
    }
  }

  // if page miss happens
  // find an invalid page -- find free entry block
  int index = findFreeEntry();
  if(index != -1) { // if free entry block is found
    // read from disk
    lines[index] = (char*)mmap( lines[index], page_len, PROT_READ | PROT_WRITE, MAP_SHARED,  fd, pNumber * page_len );
    // set entry data
    entries[index].pNumber = pNumber;
    entries[index].reference = true;
    return lines[index];
  }

  // if all lines are full.
  // seek for a victim

  index = nextVictim();
  if(index != -1) { // if victim page found
    // write back a dirty copy
    writeBack(index);
    // read a requested page from disk
    // cache it and update the entry.
    lines[index] = (char*)mmap( lines[index], page_len, PROT_READ | PROT_WRITE, MAP_SHARED,  fd, pNumber * page_len );
    entries[index].pNumber = pNumber;
    entries[index].reference = true;
    // return the corresponding line, say line[i] or line[victim]
    return lines[index];
  }
  return nullptr;
}

bool FileCache::writePage( int pNumber, char contents[] ) {
  // check pNumber is within the file length and contents have some characters
  if(pNumber < 0 || pNumber >= getNPages() || contents[0] == '\0') {
    return  false;
  }

  // locate a valid page
  // copy contents[] to the corresponding line[i].
  for(int i = 0; i < nLines; i++) {
    if(entries[i].pNumber == pNumber) { // is page is in cache
      // set entry data
      entries[i].reference = true;
      entries[i].dirty = true;
      // write contents to page
      memcpy(lines[i], contents, page_len);
      return true;
    }
  }

  // if page miss happens
  // find an invalid page
  int index = findFreeEntry();
  if(index != -1) { // if free entry/block found
    // read page from disk
    lines[index] = (char*)mmap( lines[index], page_len, PROT_READ | PROT_WRITE, MAP_SHARED,  fd, pNumber * page_len );
    // write to page
    memcpy(lines[index], contents, page_len);
    // set entry data
    entries[index].pNumber = pNumber;
    entries[index].dirty = true;
    entries[index].reference = true;
    return true;
  }


  // if all lines are full.
  // seek for a victim
  index = nextVictim();
  if(index != -1) { // if victim page found
    // write back a dirty copy
    writeBack(index);
    // read a requested page from disk
    // cache it and update the entry.
    lines[index] = (char*)mmap( lines[index], page_len, PROT_READ | PROT_WRITE, MAP_SHARED,  fd, pNumber * page_len );
    // copy contents[] to lines[victim].
    memcpy(lines[index], contents, page_len);
    // update the corresponding entry's attributes
    entries[index].pNumber = pNumber;
    entries[index].dirty = true;
    entries[index].reference = true;
    return true;
  }
  
  return false;
}