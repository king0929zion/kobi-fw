#!/bin/bash
. /workspace/work/kobi-sdk/env.sh
cd /workspace/work/kobi-fw-voice
idf.py -B /home/sandbox/kobi-build-voice $@ > /home/sandbox/vbuild.log 2>&1
echo EXIT=$? >> /home/sandbox/vbuild.log
