# On the device: the triangle test three times in a row, four at once, one killed in flight
# and one after it, against one host. After scripts/test-gpu.sh has run once:
#   adb push gpu/tests/stress.sh /data/local/tmp/idroid-gpu/test/ && adb shell sh /data/local/tmp/idroid-gpu/test/stress.sh
# (No bare `wait` in these scripts: it would wait for the host too.)
M=/data/local/tmp/idroid-gpu/test
ROOT=/data/local/tmp/idroid/root
cd $M
[ -f host.pid ] && kill $(cat host.pid) 2>/dev/null
rm -f host.log host.pid
HOME=$M TMPDIR=$M/tmp nohup bin/gpu-host -v @idroid-gpu-test > host.log 2>&1 < /dev/null &
echo $! > host.pid
i=0; until grep -q 'listening on' host.log 2>/dev/null || [ $i -ge 100 ]; do sleep 0.1; i=$((i+1)); done
run() { ./ikernel --root $ROOT --scratch $M/s$1 --panel-port 0 --gpu @idroid-gpu-test /usr/local/bin/metaltri > g$1.log 2>&1; echo "run $1: exit $? $(grep -c '^done$' g$1.log)"; }
mkdir -p s1 s2 s3 s4
# three in a row
run 1; run 1; run 1
# four at once
run 1 & p1=$!; run 2 & p2=$!; run 3 & p3=$!; run 4 & p4=$!; wait $p1 $p2 $p3 $p4
# one killed in flight
./ikernel --root $ROOT --scratch $M/s1 --panel-port 0 --gpu @idroid-gpu-test /usr/local/bin/metaltri > g1.log 2>&1 &
k=$!; sleep 0.25; kill -9 $k; wait $k 2>/dev/null; echo "killed one in flight"
sleep 1.5
run 2
sleep 1
grep -c 'context .* closed' host.log
grep 'gpu-host' host.log | tail -8
kill $(cat host.pid); rm -f host.pid
