// Two short flashes, a pause, and again, about every 1.7 s. The clock is the
// oscillator inside the FPGA: the LED is the only pin that the design uses.
module led #(parameter BITS = 28) (output reg LED);
    wire clk;                       // 160 MHz
    PF_OSC_C0 oscillator (.RCOSC_160MHZ_GL(clk));

    reg [BITS-1:0] count;           // Any start value will do: no reset.
    always @(posedge clk) begin
        count <= count + 1'b1;
        LED <= count[BITS-1:BITS-3] == 3'd0 || count[BITS-1:BITS-3] == 3'd2;
    end
endmodule
