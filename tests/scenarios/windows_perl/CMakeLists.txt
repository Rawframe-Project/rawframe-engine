# A tree that only chooses the Perl OpenSSL's Configure runs with, which
# windows_perl_test.cmake configures over and over.
cmake_minimum_required(VERSION 3.28)
project(rawframe_windows_perl NONE)
include("${RAWFRAME_SOURCE}/cmake/windows_perl.cmake")
rawframe_windows_perl(found)
message(STATUS "perl: ${found}")
