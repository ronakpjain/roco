// Shared SDRAM-window burst predicate for the crossbar and SoC ingress.
// A legal request is an aligned 32-bit INCR burst inside one 256-word row
// of the 32 MiB SDRAM window.
//
// This is a function, not a module: include it separately in each module
// that needs it so the definition lands in that module's scope.
function automatic logic ram_burst(input logic [31:0] addr, input logic [7:0] len,
                                   input logic [2:0] size, input logic [1:0] burst);
  ram_burst = addr[31:25] == 7'd8 && addr[1:0] == 0 && size == 3'd2 &&
              burst == `AXI4_BURST_INCR && len <= 15 && 9'(addr[9:2]) + 9'(len) <= 255;
endfunction
