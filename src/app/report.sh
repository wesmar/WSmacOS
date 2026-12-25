# WSmacOS © 2026 Marek Wesołowski - wesmar
# What macOS adds to a report: its version, how our drivers do, what the kernel makes of this processor, and its last
# failures. No names, no serial numbers.
title() { print "\n== $1" }
sw_vers; uname -v; uptime
title "Processor"
sysctl machdep.cpu.brand_string machdep.cpu.family machdep.cpu.model machdep.cpu.stepping machdep.cpu.features machdep.cpu.leaf7_features machdep.cpu.extfeatures \
    hw.ncpu hw.physicalcpu hw.memsize hw.tbfrequency machdep.tsc.frequency 2>/dev/null
title "Drivers of WSmacOS"
kextstat 2>/dev/null | grep -v com.apple | sed 's/<.*//'
ioclasscount | grep -E 'HyperV|HV[A-Z]|Reims' | sort
ioreg -l -w0 | grep -oE '"HV[A-Za-z0-9]+" = [^,}]*' | grep -vE 'HV(Instance|Type|Channel)"' | sort | uniq -c
title "Graphics"
system_profiler SPDisplaysDataType 2>/dev/null | grep -viE 'serial|uuid'
title "Memory and storage"
vm_stat; sysctl vm.swapusage; df -h / /System/Volumes/Data
title "Busiest programs"
ps -Aceo pcpu,rss,comm -r | head -12
title "Last failures"
for f in /Library/Logs/DiagnosticReports/*(.Nom[1,8]) /Users/*/Library/Logs/DiagnosticReports/*(.Nom[1,8]); do print -r -- "${f:t}"; done
for f in /Library/Logs/DiagnosticReports/*.panic(.Nom[1,2]); do
    title "${f:t}"
    head -c 9000 "$f" | tr -d '\\' | grep -viE 'crashReporterKey|serial|incident'
done
exit 0
