// behavioural model of the core's spram (Altera altsyncram: registered address, unregistered output,
// new data on read during write, powers up zero)
module spram #(parameter ADDRWIDTH=8, DATAWIDTH=8, NUMWORDS=1<<ADDRWIDTH)
(
	input clock, input [ADDRWIDTH-1:0] address, input [DATAWIDTH-1:0] data, input wren,
	output reg [DATAWIDTH-1:0] q
);
	reg [DATAWIDTH-1:0] mem[0:NUMWORDS-1];
	integer i; initial begin for (i = 0; i < NUMWORDS; i = i + 1) mem[i] = 0; q = 0; end
	always @(posedge clock) begin
		if (wren) begin mem[address] <= data; q <= data; end
		else q <= mem[address];
	end
endmodule
