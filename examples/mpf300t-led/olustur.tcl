# LED tasarimindan DAT dosyasi uretir. Libero: Project > Execute Script.
# Once asagidaki uc satiri kendi kartina gore doldur.

set CIP      ""          ;# Cipin ustunde yazan, ornek: MPF300T-1FCG1152E
set LED_PIN  ""          ;# LED'in bagli oldugu FPGA pini, kartin semasindan
set LED_VOLT ""          ;# O pinin bankasinin gerilimi (VDDI): 1.2 1.5 1.8 2.5 3.3

# ---------------------------------------------------------------------------
proc stop {text} { puts "HATA: $text"; error $text }

if {![regexp {^(MPF[0-9]+[A-Z]*)-([12]?)([A-Z]+[0-9]+N?)([EI]?)$} [string toupper [string trim $CIP]] - die speed package range]} {
    stop "CIP satirini cipin ustunde yazdigi gibi doldur, ornek: MPF300T-1FCG1152E"
}
# The pins depend on the package, and the IDCODE does not tell it: a wrong one
# would not be noticed before the design drives the wrong pins.
set packages {FCG1152 FCG784 FCG784N FCG484 FCVG484 FCSG536}
if {[string match MPF300* $die] && $package ni $packages} {
    stop "$die cipinin $package paketi yok. Olanlar: $packages. Cipin ustundeki yaziya yeniden bak."
}
if {![regexp {^[A-Z]{1,2}[0-9]{1,2}$} [set LED_PIN [string toupper [string trim $LED_PIN]]]]} {
    stop "LED_PIN satirina kartinin semasindaki FPGA pinini yaz, ornek: F22"
}
set standards {1.2 LVCMOS12 1.5 LVCMOS15 1.8 LVCMOS18 2.5 LVCMOS25 3.3 LVCMOS33}
if {![dict exists $standards $LED_VOLT]} { stop "LED_VOLT su degerlerden biri olmali: [dict keys $standards]" }
set speed [expr {$speed eq "" ? "STD" : "-$speed"}]
set range [dict get {E EXT I IND {} COM} $range]

set here [file dirname [file normalize [info script]]]
set project $here/proje
if {[file exists $project]} { stop "$project zaten var. Yeniden uretmek icin o klasoru sil." }

set f [open $here/led_io.pdc w]
puts $f "set_io -port_name {LED} -pin_name $LED_PIN -fixed true -io_std [dict get $standards $LED_VOLT] -DIRECTION OUTPUT"
close $f

new_project -location $project -name {led} -project_description {} -block_mode 0 \
    -standalone_peripheral_initialization 0 -instantiate_in_smartdesign 1 -ondemand_build_dh 1 \
    -hdl {VERILOG} -family {PolarFire} -die $die -package $package -speed $speed -die_voltage {1.0} \
    -part_range $range -adv_options {IO_DEFT_STD:LVCMOS 1.8V} -adv_options {RESTRICTPROBEPINS:1} \
    -adv_options {RESTRICTSPIPINS:0} -adv_options "TEMPR:$range" -adv_options "VOLTR:$range"

# The oscillator. Libero downloads the core if it is not there yet.
create_and_configure_core -core_vlnv {Actel:SgCore:PF_OSC:*} -download_core -component_name {PF_OSC_C0} -params {\
"RCOSC_2MHZ_CLK_DIV_EN:false"  \
"RCOSC_2MHZ_GL_EN:false"  \
"RCOSC_2MHZ_NGMUX_EN:false"  \
"RCOSC_160MHZ_CLK_DIV_EN:false"  \
"RCOSC_160MHZ_GL_EN:true"  \
"RCOSC_160MHZ_NGMUX_EN:false"   }

import_files -hdl_source $here/led.v
build_design_hierarchy
set_root -module {led::work}
import_files -io_pdc $here/led_io.pdc
organize_tool_files -tool {PLACEROUTE} -file $project/constraint/io/led_io.pdc -module {led::work} -input_type {constraint}
run_tool -name {CONSTRAINT_MANAGEMENT}
derive_constraints_sdc
save_project

foreach tool {SYNTHESIZE PLACEROUTE VERIFYTIMING GENERATEPROGRAMMINGDATA GENERATEPROGRAMMINGFILE} {
    puts "--- $tool"
    run_tool -name $tool
}

# No security settings: the FPGA stays open for the next design.
export_bitstream_file -file_name {led} -export_dir $here -format {DAT} \
    -trusted_facility_file 1 -trusted_facility_file_components {FABRIC}
save_project
set dat [glob -nocomplain $here/led*.dat]
if {$dat eq ""} { stop "DAT dosyasi olusmadi. Libero'nun mesajlarina bak." }
puts "TAMAM: [join $dat {, }] dosyasini http://wjtag.local sayfasina birak."
