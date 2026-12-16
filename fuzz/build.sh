#!/bin/bash -eu
# Copyright 2021 Google LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
################################################################################

mkdir build-dir && cd build-dir
cmake -DENABLE_ROARING_TESTS=OFF ..
make -j$(nproc)

$CC $CFLAGS  \
     -I$SRC/croaring/include \
     -c $SRC/croaring_fuzzer.c -o fuzzer.o

$CXX $CXXFLAGS $LIB_FUZZING_ENGINE fuzzer.o   \
     -o $OUT/croaring_fuzzer $SRC/croaring/build-dir/src/libroaring.a

$CXX $CFLAGS $CXXFLAGS  \
     -I$SRC/croaring/include \
     -I$SRC/croaring \
     -c $SRC/croaring_fuzzer_cc.cc -o fuzzer_cc.o

$CXX $CXXFLAGS $LIB_FUZZING_ENGINE fuzzer_cc.o   \
     -o $OUT/croaring_fuzzer_cc $SRC/croaring/build-dir/src/libroaring.a

zip $OUT/croaring_fuzzer_seed_corpus.zip $SRC/croaring/tests/testdata/*bin
cp $SRC/croaring/tests/testdata/*bin $OUT/

# 64-bit C API fuzzer (croaring_fuzzer64)
$CC $CFLAGS  \
     -I$SRC/croaring/include \
     -c $SRC/croaring_fuzzer64.c -o fuzzer64.o

$CXX $CXXFLAGS $LIB_FUZZING_ENGINE fuzzer64.o   \
     -o $OUT/croaring_fuzzer64 $SRC/croaring/build-dir/src/libroaring.a

python3 $SRC/croaring_fuzzer64_gen_seeds.py $OUT/croaring_fuzzer64_seed_corpus.zip
cp $SRC/croaring_fuzzer64.dict $OUT/
cp $SRC/croaring_fuzzer64.options $OUT/croaring_fuzzer64.options

# 32-bit C API surface fuzzer (croaring_fuzzer_many)
$CC $CFLAGS  \
     -I$SRC/croaring/include \
     -c $SRC/croaring_fuzzer_many.c -o fuzzer_many.o

$CXX $CXXFLAGS $LIB_FUZZING_ENGINE fuzzer_many.o   \
     -o $OUT/croaring_fuzzer_many $SRC/croaring/build-dir/src/libroaring.a

python3 $SRC/croaring_fuzzer_many_gen_seeds.py $OUT/croaring_fuzzer_many_seed_corpus.zip
cp $SRC/croaring_fuzzer_many.dict $OUT/
cp $SRC/croaring_fuzzer_many.options $OUT/

# C++ 64-bit differential fuzzer (croaring_fuzzer_cc64)
$CXX $CFLAGS $CXXFLAGS  \
     -I$SRC/croaring/include \
     -I$SRC/croaring \
     -c $SRC/croaring_fuzzer_cc64.cc -o fuzzer_cc64.o

$CXX $CXXFLAGS $LIB_FUZZING_ENGINE fuzzer_cc64.o   \
     -o $OUT/croaring_fuzzer_cc64 $SRC/croaring/build-dir/src/libroaring.a

cp $SRC/croaring_fuzzer_cc64.options $OUT/
