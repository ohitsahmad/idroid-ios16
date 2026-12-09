# On the device: ikernel's own guest tests with and without a GPU's host beside them, and the
# Metal device test with no GPU and with the record. After scripts/test-guest.sh (the test
# programs in the root) and scripts/test-gpu.sh (everything else) have run once:
#   adb push gpu/tests/regress.sh /data/local/tmp/idroid-gpu/test/ && adb shell sh /data/local/tmp/idroid-gpu/test/regress.sh
M=/data/local/tmp/idroid-gpu/test
ROOT=/data/local/tmp/idroid/root
cd $M
rm -f host.log
HOME=$M TMPDIR=$M/tmp nohup bin/gpu-host @idroid-gpu-test > host.log 2>&1 < /dev/null &
H=$!
i=0; until grep -q 'listening on' host.log 2>/dev/null || [ $i -ge 100 ]; do sleep 0.1; i=$((i+1)); done
for t in foundation spawn fork xpcreply xpcburst workloops killed mementry portchurn; do
  for g in "" "--gpu @idroid-gpu-test"; do
    ./ikernel --root $ROOT --scratch $M/s1 --panel-port 0 $g /usr/local/bin/$t > r.log 2>&1
    if grep -q '^done$' r.log; then echo "ok      $t ${g:+(gpu)}"; else echo "FAILED  $t ${g:+(gpu)}"; tail -3 r.log; fi
  done
done
./ikernel --root $ROOT --scratch $M/s1 --panel-port 0 /usr/local/bin/metaldev > r.log 2>&1; echo "metaldev without a GPU: exit $? ($(grep -h '^metaldev' r.log | tail -1))"
./ikernel --root $ROOT --scratch $M/s1 --panel-port 0 --gpu-record $M/adreno840.igdv /usr/local/bin/metaldev > r.log 2>&1; echo "metaldev with the record: exit $? ($(grep -h '^metaldev' r.log | head -1))"
kill $H
