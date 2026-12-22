// The RESET line of the serial bus (T332 D4). A machine reset pulls the port's RESET low, as the original machines do, so a real drive on the port resets
// with the machine. IEC_RESET_O = 1 pulls the line low, as the port's other outputs do. Only our own reset is driven, so the port never latches itself low.
// The built-in drive hears the bus line too (bus_rst_n_i); our own pull is taken out of what it hears, because whether that drive resets with the
// machine is a setting of its own (DR_RESET b1). A reset shorter than 2^MIN_BITS clocks is made that long: a real drive's reset input needs milliseconds. The mask outlasts the pull by 2^MASK_BITS clocks: the line rises through the pull-up.
module iec_reset #(
    parameter MIN_BITS  = 20,                   // 10.5 ms at 100 MHz
    parameter MASK_BITS = 14                    // 164 us at 100 MHz
) (
    input  wire clk,                            // the machine
    input  wire machine_rst,                    // 1 = the machine is in reset
    input  wire cpu_clk,                        // the drive, the port
    input  wire port_off,                       // level: release the port
    output reg  port_reset_o = 1'b0,            // the pin, 1 = pull low
    input  wire bus_rst_n_i,                    // the line as the host reads it (cpu_clk), 0 = low
    output wire drv_rst_n_o                     // the line without our own pull, for the built-in drive
);
    reg rst_r = 1'b0;
    always @(posedge clk) rst_r <= machine_rst;
    (* ASYNC_REG = "TRUE" *) reg [1:0] rst_s = 2'b00, off_s = 2'b00;
    reg [MIN_BITS:0]  hold = {(MIN_BITS+1){1'b0}};
    wire              pull = rst_s[1] | hold[MIN_BITS];
    reg [MASK_BITS:0] mask = {(MASK_BITS+1){1'b0}};
    always @(posedge cpu_clk) begin
        rst_s <= {rst_s[0], rst_r};
        off_s <= {off_s[0], port_off};
        if (rst_s[1] && !hold[MIN_BITS]) hold <= {1'b1, {MIN_BITS{1'b0}}};       // counts from the start of the reset
        else if (hold[MIN_BITS]) hold <= hold + 1'b1;
        port_reset_o <= pull & ~off_s[1];
        if (pull) mask <= {1'b1, {MASK_BITS{1'b0}}};
        else if (mask[MASK_BITS]) mask <= mask + 1'b1;       // wraps to 0 after 2^MASK_BITS clocks
    end
    assign drv_rst_n_o = bus_rst_n_i | mask[MASK_BITS];
endmodule
