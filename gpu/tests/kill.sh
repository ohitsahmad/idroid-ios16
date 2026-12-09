# On the device: the triangle test killed at seven points of its run, then one run to its end:
# the host outlives each and closes what the killed ones held. After scripts/test-gpu.sh has
# run once:
#   adb push gpu/tests/kill.sh /data/local/tmp/idroid-gpu/test/ && adb shell sh /data/local/tmp/idroid-gpu/test/kill.sh
M=/data/local/tmp/idroid-gpu/test
ROOT=/data/local/tmp/idroid/root
cd $M
rm -f host.log host.pid
HOME=$M TMPDIR=$M/tmp nohup bin/gpu-host -v @idroid-gpu-test > host.log 2>&1 < /dev/null &
H=$!
i=0; until grep -q 'listening on' host.log 2>/dev/null || [ $i -ge 100 ]; do sleep 0.1; i=$((i+1)); done
for d in 0.02 0.04 0.06 0.08 0.10 0.12 0.15; do
  ./ikernel --root $ROOT --scratch $M/s1 --panel-port 0 --gpu @idroid-gpu-test /usr/local/bin/metaltri > g1.log 2>&1 &
  k=$!; sleep $d; kill -9 $k 2>/dev/null && r=killed || r=finished; wait $k 2>/dev/null
  echo "after $d s: $r, $(grep -c '^metaltri' g1.log) lines of output"
done
sleep 2
./ikernel --root $ROOT --scratch $M/s2 --panel-port 0 --gpu @idroid-gpu-test /usr/local/bin/metaltri > g2.log 2>&1; echo "afterwards: exit $? done $(grep -c '^done$' g2.log)"
sleep 1
echo "opened $(grep -c 'opened' host.log), contexts $(grep -c 'at slot' host.log), closed $(grep -c 'context .* closed' host.log), gone $(grep -c ' gone' host.log)"
grep 'gpu-host' host.log | grep -v "opened\|gone\|at slot\|closed (" | tail -12
kill -0 $H 2>/dev/null && echo "host alive" || echo "HOST DIED"
kill $H
