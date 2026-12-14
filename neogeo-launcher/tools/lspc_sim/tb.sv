// Testbench wrapper: LSPC2 (MiSTer core, Furrtek) with VRAM models, CPU register port driven from C++
module tb(
  input clk, input reset_n,
  input [3:1] cpu_a, input [15:0] cpu_dout, input cpu_we_n, input cpu_oe_n,
  output [15:0] cpu_din,
  output [8:0] pixelc, output [8:0] rasterc,
  output [14:0] sva, output [10:0] fva, output boe, output bwe, output cwe,
  output [15:0] svd_out, output [15:0] fvd_out,
  output ipl0, output ipl1, output bnkb, output chbl, output hsync,
  output [1:0] vram_cycle,
  output [23:0] pbus, output pck1n, output ld1, output ld2,
  output [11:0] pa, output en6,
  input [1:0] cmc_type
);
  import "DPI-C" function longint crom_get(input int a);
  import "DPI-C" function int srom_get(input int a);
  reg ph = 0;
  always @(posedge clk) ph <= ~ph;
  wire en_p = ~ph, en_n = ph;
  reg [15:0] svram[0:32767];
  reg [15:0] fvram[0:2047];
  reg [15:0] svq, fvq;
  wire [14:0] SVA; wire [10:0] FVA; wire [15:0] SVD, FVD; wire BOE, BWE, CWE;
  // like the core's spram: registered address, new data on read during write
  always @(posedge clk) begin
    if (~BWE) begin svram[SVA] <= SVD; svq <= SVD; end else svq <= svram[SVA];
    if (~CWE) begin fvram[FVA] <= FVD; fvq <= FVD; end else fvq <= fvram[FVA];
  end
  wire [15:0] M68K_DATA = cpu_oe_n ? cpu_dout : 16'hzzzz;
  wire [23:16] PBUS_IO;
  wire [15:0] PBUS_OUT;
  reg [7:0] lo[0:65535]; reg [7:0] loq; wire nPOE;
  always @(posedge clk) loq <= lo[PBUS_OUT];
  assign PBUS_IO = nPOE ? loq : 8'hzz;
  wire PCK1N, LD1, LD2;
  wire [3:0] WE, CK; wire SS1, SS2, CHG, CA4, S2H1, S1H1, LOAD, H, EVEN1;
  wire PCK1_EN_P, PCK2_EN_P, PCK2_EN_N, nRESETP, DOTA, DOTB, CHBL_W, BNKB_W;
  wire CLK_EN_12M_N, CLK_EN_6MB, CLK_EN_1HB;
  clocks_sync CLKS(.CLK(clk), .CLK_EN_24M_P(en_p), .CLK_EN_24M_N(en_n), .nRESETP(nRESETP),
    .CLK_24M(), .CLK_12M(), .CLK_68KCLK(), .CLK_68KCLKB(), .CLK_EN_68K_P(), .CLK_EN_68K_N(), .CLK_6MB(), .CLK_1HB(),
    .CLK_EN_12M(), .CLK_EN_12M_N(CLK_EN_12M_N), .CLK_EN_6MB(CLK_EN_6MB), .CLK_EN_1HB(CLK_EN_1HB));
  // NEO-273 address latches; ROM data from the launcher's graphics (ideal memory, valid one clock later)
  wire [19:0] C_LATCH; wire [15:0] S_LATCH; reg [3:0] C_LATCH_EXT;
  wire [23:0] PB = {PBUS_IO, PBUS_OUT};
  neo_273 N273(.CLK(clk), .PBUS(PB[19:0]), .PCK1B_EN(PCK1N), .PCK2B_EN(PCK2_EN_N), .C_LATCH(C_LATCH), .S_LATCH(S_LATCH));
  always @(posedge clk) if (PCK1N) C_LATCH_EXT <= PB[23:20];
  // NEO-CMC FIX bank switching as the core models it (TYPE from its romsets.xml)
  wire [14:0] FIXMAP_ADDR; wire [1:0] FIX_BANK;
  neo_cmc CMC(.CLK(clk), .PCK2B_EN(PCK2_EN_N), .PBUS(PB[14:0]), .TYPE(cmc_type), .ADDR(FIXMAP_ADDR[10:0]), .BANK(FIX_BANK));
  reg [63:0] CR_DOUBLE; reg [15:0] SROM_DATA; reg [2:0] p2d;
  always @(posedge clk) begin
    CR_DOUBLE <= crom_get({C_LATCH_EXT, C_LATCH});
    p2d <= {p2d[1:0], PCK2_EN_N};
    if (p2d[1]) SROM_DATA <= srom_get({14'd0, FIX_BANK, S_LATCH})[15:0];   // fetched after PCK2 with the bank then
  end
  wire [7:0] FIXD = S2H1 ? SROM_DATA[15:8] : SROM_DATA[7:0];
  wire [3:0] GAD, GBD;
  zmc2_dot ZMC2(.CLK(clk), .CLK_EN_12M_N(CLK_EN_12M_N), .EVEN(EVEN1), .LOAD(LOAD), .H(H),
    .CR(CA4 ? CR_DOUBLE[63:32] : CR_DOUBLE[31:0]), .GAD(GAD), .GBD(GBD), .DOTA(DOTA), .DOTB(DOTB));
  neo_b1 B1(.CLK(clk), .CLK_EN_6MB(CLK_EN_6MB), .CLK_EN_1HB(CLK_EN_1HB), .S1H1(S1H1),
    .A23I(1'b0), .A22I(1'b0), .M68K_ADDR_U(5'd0), .M68K_ADDR_L(12'd0), .nLDS(1'b1), .RW(1'b1), .nAS(nas_pulse),
    .PBUS(PB), .FIXD(FIXD), .PCK1_EN(PCK1_EN_P), .PCK2_EN(PCK2_EN_P), .CHBL(CHBL_W), .BNKB(BNKB_W),
    .GAD(GAD), .GBD(GBD), .WE(WE), .CK(CK), .TMS0(CHG), .LD1(LD1), .LD2(LD2), .SS1(SS1), .SS2(SS2),
    .PA(pa), .EN_FIX(1'b1), .DOGE(1'b1), .nRST(reset_n), .nRESET(), .nHALT());
  assign en6 = CLK_EN_6MB;
  // one bus cycle outside the palette range so B1 selects video on PA (nCPU_ACCESS)
  reg [3:0] nas_cnt = 0; always @(posedge clk) if (nas_cnt != 4'hF) nas_cnt <= nas_cnt + 1'b1;
  wire nas_pulse = nas_cnt != 4'h8;
  lspc2_a2_sync LSPC(
    .CLK(clk), .CLK_EN_24M_P(en_p), .CLK_EN_24M_N(en_n), .RESET(reset_n),
    .PBUS_OUT(PBUS_OUT), .PBUS_IO(PBUS_IO),
    .M68K_ADDR(cpu_a), .M68K_DATA(M68K_DATA), .LSPOE(cpu_oe_n), .LSPWE(cpu_we_n),
    .DOTA(DOTA), .DOTB(DOTB), .CA4(CA4), .S2H1(S2H1), .S1H1(S1H1), .LOAD(LOAD), .H(H), .EVEN1(EVEN1),
    .PCK1_EN_P(PCK1_EN_P), .PCK2_EN_P(PCK2_EN_P), .PCK2_EN_N(PCK2_EN_N), .CHG(CHG), .WE(WE), .CK(CK),
    .SS1(SS1), .SS2(SS2), .nRESETP(nRESETP), .FIXMAP_ADDR(FIXMAP_ADDR),
    .IPL0(ipl0), .IPL1(ipl1), .CD_VBLANK_IRQ_EN(1'b1), .CD_TIMER_IRQ_EN(1'b1),
    .HSYNC(hsync), .CHBL(CHBL_W), .BNKB(BNKB_W),
    .SVRAM_ADDR(SVA), .SVRAM_DATA_IN({16'h0, svq}), .SVRAM_DATA_OUT(SVD), .BOE(BOE), .BWE(BWE),
    .FVRAM_ADDR(FVA), .FVRAM_DATA_IN(fvq), .FVRAM_DATA_OUT(FVD), .CWE(CWE),
    .VMODE(1'b0), .VRAM_CYCLE(vram_cycle), .nPBUS_OUT_EN(nPOE), .PCK1_EN_N(PCK1N), .LD1(LD1), .LD2(LD2)
  );
  assign cpu_din = M68K_DATA; assign chbl = CHBL_W; assign bnkb = BNKB_W;
  assign pixelc = LSPC.PIXELC; assign rasterc = LSPC.RASTERC;
  assign sva = SVA; assign fva = FVA; assign boe = BOE; assign bwe = BWE; assign cwe = CWE;
  assign pbus = {PBUS_IO, PBUS_OUT}; assign pck1n = PCK1N; assign ld1 = LD1; assign ld2 = LD2;
  assign svd_out = SVD; assign fvd_out = FVD;
  export "DPI-C" function vram_set;
  function void vram_set(input int a, input int v);
    if (a < 32768) svram[a] = v[15:0]; else fvram[a - 32768] = v[15:0];
  endfunction
  export "DPI-C" function lo_set;
  function void lo_set(input int a, input int v);
    lo[a] = v[7:0];
  endfunction
endmodule
