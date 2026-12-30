. "$(dirname "$0")/env.sh"
cd ~/loaderbuild/work/boot/u-boot
ls cmd/thea_nand.o && aarch64-linux-gnu-objdump -d cmd/thea_nand.o > /tmp/tn.s
for v in 'THM1:0x4d31:0x5448' 'NOTE_AMIGA:0x454d:0x5448'; do IFS=:; set -- $v; unset IFS
  echo "$1 low-half uses: $(grep -c "#$2" /tmp/tn.s)"; done
strings cmd/thea_nand.o | grep -E "^thea_taps$|THEA: " 
grep -c . u-boot.bin >/dev/null; strings u-boot.bin | grep -c "thea_taps"
python3 -I -c 'import struct,sys
d=open("u-boot.bin","rb").read()
for n,v in (("can address",0x07000118),("CAN_AMIGA",0x54484d31),("NOTE_AMIGA",0x5448454d)):
    lo,hi=v&0xffff,v>>16
    w=[struct.unpack_from("<I",d,i)[0] for i in range(0,len(d)-3,4)]
    print(n, "movz/movk pairs:", sum(1 for i,x in enumerate(w) if (x&0xff800000) in (0x52800000,0x72800000) and ((x>>5)&0xffff)==lo))'
