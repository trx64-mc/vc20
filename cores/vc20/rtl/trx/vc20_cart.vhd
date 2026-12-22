-- TRX VC-20 core (T350): the cartridge slot. Written for this project (TREX), no upstream code.
-- One common port to the machine and one to the DDR2; a cartridge type is a small module that turns the machine's address into an image address or a
-- RAM / battery memory selection (megacart.vhd is the first). The type is the register CART_TYPE (the numbers of VICE's .crt header: 1 Mega-Cart, 2 Behr Bonz,
-- 3 Vic Flash Plugin, 4 UltiMem, 5 Final Expansion 3, 6 Rabbit, 7 Super Expander, 8 Mikro Assembler, 9 Write Now, 10 Minimon); all of them are built (0 is the plain type).
-- 3, 4 and 5 are the flash cartridges (S11, S12): their flash and RAM are in the DDR2 behind vc20_cartmem, the chip's commands are vc20_flash, the pieces the machine
-- changed are in vc20_dirty for the app's write-back; CART_MAP b0 of the UltiMem says the 512 KB model. A fill (an erase, the clear of the RAM) ends with the cache
-- emptied: the chip's busy covers the fill and the sweep of the cache, so that what it answers after an erase is never a line from before it.
-- The machine side (vic20.vhd): the CPU's bus (address, R/W, data, the block and I/O selects, one clock per CPU cycle) in; out: which access reads the image
-- (rom, with the byte), which one the cartridge's RAM or battery memory takes (ram, ramwr, nv: the arrays of the machine serve them), the cartridge's reset.
-- `hold` is high while the image byte is not there: the caller takes the machine's clock enable away (vc20_core.vhd).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_cart is
  generic (SPEEDUP : positive := 1);
  port (
    clk        : in  std_logic;                       -- sys_clk
    cart_en    : in  std_logic;                       -- CART_CTRL b0: a cartridge is in the slot
    cart_type  : in  std_logic_vector(7 downto 0);
    cart_map   : in  std_logic_vector(7 downto 0);    -- the plain type: b0 $2000, b1 $4000, b2 $6000, b3 $A000 (8 KB each, at 0, 8 KB, 16 KB, 24 KB of the image)
    pwr_clr    : in  std_logic;                       -- one clock: the cartridge was taken out or put in (a power cycle of it)
    btn_rst_n  : in  std_logic;                       -- low: the machine is reset by anything but the cartridge's own reset
    cena       : in  std_logic;
    bus_addr   : in  std_logic_vector(15 downto 0);
    bus_wr_n   : in  std_logic;
    bus_data   : in  std_logic_vector(7 downto 0);
    sel_io2    : in  std_logic;
    sel_io3    : in  std_logic;
    sel_blk123 : in  std_logic;
    sel_blk5   : in  std_logic;
    sel_ram123 : in  std_logic;
    ram3k      : out std_logic;                       -- the cartridge's 3 KB RAM at $0400-$0FFF (Super Expander, Mikro Assembler): the machine's RAM123 array answers whatever the memory expansion says
    act        : out std_logic;                       -- the cartridge takes over the memory expansion (the Mega-Cart); a plain image does not
    rom        : out std_logic;
    rom_byte   : out std_logic_vector(7 downto 0);
    ram        : out std_logic;
    ramwr      : out std_logic;
    nv         : out std_logic;
    soft_reset : out std_logic;
    hold       : out std_logic;
    st_miss    : out std_logic_vector(15 downto 0);
    st_hold    : out std_logic_vector(15 downto 0);
    ui_clk     : in  std_logic;
    ui_rst     : in  std_logic;
    c_addr     : out std_logic_vector(26 downto 0);
    c_cmd      : out std_logic_vector(2 downto 0);
    c_en       : out std_logic;
    c_rdy      : in  std_logic;
    c_rd_data  : in  std_logic_vector(127 downto 0);
    c_rd_valid : in  std_logic;
    c_wdf_data : out std_logic_vector(127 downto 0);
    c_wdf_mask : out std_logic_vector(15 downto 0);
    c_wdf_wren : out std_logic;
    dirty_idx  : in  std_logic_vector(10 downto 0);   -- the register block's side (cpu_clk values, stable while a command is open)
    dirty_cmd  : in  std_logic;                       -- toggles
    dirty_any_clr : in std_logic;                     -- toggles
    dirty_res  : out std_logic;
    dirty_ack  : out std_logic;
    dirty_any  : out std_logic;
    flash_busy : out std_logic
  );
end entity;

architecture rtl of vc20_cart is
  function gate (v : std_logic_vector(20 downto 0); e : std_logic) return std_logic_vector is
  begin
    if e = '1' then return v; end if;
    return (v'range => '0');
  end function;
  signal is_mega   : std_logic;
  signal mc_rom, mc_ram, mc_ramwr, mc_nv, mc_soft : std_logic;
  signal mc_addr   : std_logic_vector(20 downto 0);
  signal img_rd    : std_logic;
  signal img_addr  : std_logic_vector(20 downto 0);
  signal cm_hold   : std_logic;
  signal cm_byte   : std_logic_vector(7 downto 0);
  signal is_plain, plain_rom : std_logic;
  signal plain_addr : std_logic_vector(20 downto 0);
  signal plain_idx : std_logic_vector(1 downto 0);
  -- the types of a plain ROM kind: one module each, an enable from the register CART_TYPE, the image address and a read select
  signal en_bb, en_rb, en_mm, en_se, en_ma, en_wn : std_logic;
  signal bb_rom, rb_rom, mm_rom, se_rom, ma_rom, wn_rom, bb_soft, se_ram, ma_ram : std_logic;
  signal bb_addr, rb_addr, mm_addr, se_addr, ma_addr, wn_addr : std_logic_vector(20 downto 0);
  -- the flash cartridges
  signal en_fe, en_vf, en_um, is_fc : std_logic;
  signal fe_acc, fe_fl, fe_rr, vf_acc, vf_fl, vf_rr, um_acc, um_fl, um_rr, um_soft : std_logic;
  signal fe_a, vf_a, um_a : std_logic_vector(23 downto 0);
  signal fe_q, vf_q, um_q : std_logic_vector(7 downto 0);
  signal f_acc, f_fl, f_rr : std_logic;
  signal f_a, lk_addr, cm_addr : std_logic_vector(23 downto 0);
  signal f_q : std_logic_vector(7 downto 0);
  signal ftype : std_logic_vector(1 downto 0);
  signal fl_rst, fl_ev_rd, fl_ev_wr, fl_ovr, fl_sub3, fl_prog_now, fl_prog_ok, fl_go, fl_busy_s, fl_done, fl_pend : std_logic;
  signal fl_ovr_q : std_logic_vector(7 downto 0);
  signal fl_line, fl_cnt : unsigned(19 downto 0);
  signal mk_go : std_logic;
  signal mk_piece : unsigned(10 downto 0);
  signal mk_cnt : unsigned(11 downto 0);
  signal f_rd, cm_rd, cm_wr, cm_inval : std_logic;
  signal fill_go, fill_busy, fill_end, fb_prev, cm_idle, cm_wbusy, fl_busy_in : std_logic := '0';
  signal fill_line, fill_cnt : unsigned(19 downto 0);
  signal fill_val : std_logic_vector(7 downto 0);
  signal en_q, clr_pend, clr_act, clr_hold, clr_go : std_logic := '0';
  signal clr_line, clr_cnt : unsigned(19 downto 0);
begin
  is_mega <= '1' when cart_en = '1' and cart_type = x"01" else '0';
  act <= is_mega or is_fc;

  mega : entity work.megacart
    port map (clk => clk, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena,
              vic_addr => bus_addr, vic_wr_n => bus_wr_n, vic_io2 => sel_io2, vic_io3 => sel_io3,
              vic_blk123 => sel_blk123, vic_blk5 => sel_blk5, vic_ram123 => sel_ram123, vic_data => bus_data,
              rom_en => mc_rom, rom_addr => mc_addr, ram_en => mc_ram, ram_wr => mc_ramwr, nv_en => mc_nv,
              soft_reset => mc_soft);

  -- the plain type (VICE's generic cartridge, .crt type 0): up to four 8 KB blocks of the image shown at $2000, $4000, $6000 and $A000, the memory expansion stays
  is_plain <= '1' when cart_en = '1' and cart_type = x"00" else '0';
  plain_idx <= std_logic_vector(unsigned(bus_addr(14 downto 13)) - 1) when sel_blk123 = '1' else "11";
  plain_rom <= is_plain and ((sel_blk123 and cart_map(to_integer(unsigned(plain_idx)))) or (sel_blk5 and cart_map(3)));
  plain_addr <= "000000" & plain_idx & bus_addr(12 downto 0);

  en_bb <= '1' when cart_en = '1' and cart_type = x"02" else '0';
  en_rb <= '1' when cart_en = '1' and cart_type = x"06" else '0';
  en_se <= '1' when cart_en = '1' and cart_type = x"07" else '0';
  en_ma <= '1' when cart_en = '1' and cart_type = x"08" else '0';
  en_wn <= '1' when cart_en = '1' and cart_type = x"09" else '0';
  en_mm <= '1' when cart_en = '1' and cart_type = x"0A" else '0';

  behr : entity work.behrbonz
    port map (clk => clk, en => en_bb, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena, bus_addr => bus_addr, bus_wr_n => bus_wr_n, bus_data => bus_data,
              sel_io3 => sel_io3, sel_blk123 => sel_blk123, sel_blk5 => sel_blk5, rom => bb_rom, addr => bb_addr, soft_reset => bb_soft);
  rabbit : entity work.rabbit
    port map (en => en_rb, bus_addr => bus_addr, sel_io2 => sel_io2, sel_io3 => sel_io3, rom => rb_rom, addr => rb_addr);
  minimon : entity work.minimon
    port map (en => en_mm, bus_addr => bus_addr, sel_io2 => sel_io2, sel_io3 => sel_io3, rom => mm_rom, addr => mm_addr);
  superexp : entity work.superexpander
    port map (en => en_se, bus_addr => bus_addr, sel_blk5 => sel_blk5, rom => se_rom, addr => se_addr, ram3k => se_ram);
  mikro : entity work.mikroassembler
    port map (en => en_ma, bus_addr => bus_addr, sel_blk123 => sel_blk123, sel_blk5 => sel_blk5, rom => ma_rom, addr => ma_addr, ram3k => ma_ram);
  writenow : entity work.writenow
    port map (en => en_wn, bus_addr => bus_addr, sel_io2 => sel_io2, sel_blk5 => sel_blk5, rom => wn_rom, addr => wn_addr);

  -- the flash cartridges (CART_TYPE 3 Vic Flash Plugin, 4 UltiMem, 5 Final Expansion 3): each mapper turns the CPU's access into a place in the cartridge's window
  en_vf <= '1' when cart_en = '1' and cart_type = x"03" else '0';
  en_um <= '1' when cart_en = '1' and cart_type = x"04" else '0';
  en_fe <= '1' when cart_en = '1' and cart_type = x"05" else '0';
  is_fc <= en_vf or en_um or en_fe;
  fe3 : entity work.vc20_fe3
    port map (clk => clk, en => en_fe, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena, bus_addr => bus_addr, bus_wr_n => bus_wr_n, bus_data => bus_data,
              acc => fe_acc, fl => fe_fl, a => fe_a, reg_rd => fe_rr, reg_q => fe_q);
  vfp : entity work.vc20_vfp
    port map (clk => clk, en => en_vf, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena, bus_addr => bus_addr, bus_wr_n => bus_wr_n, bus_data => bus_data,
              acc => vf_acc, fl => vf_fl, a => vf_a, reg_rd => vf_rr, reg_q => vf_q);
  ultimem : entity work.vc20_ultimem
    port map (clk => clk, en => en_um, reset_n => btn_rst_n, pwr_clr => pwr_clr, cena => cena, small => cart_map(0), bus_addr => bus_addr, bus_wr_n => bus_wr_n,
              bus_data => bus_data, acc => um_acc, fl => um_fl, a => um_a, reg_rd => um_rr, reg_q => um_q, soft_reset => um_soft);
  f_acc <= fe_acc or vf_acc or um_acc;
  f_fl  <= fe_fl or vf_fl or um_fl;
  f_rr  <= fe_rr or vf_rr or um_rr;
  f_a   <= fe_a or vf_a or um_a;
  f_q   <= (fe_q and (7 downto 0 => fe_rr)) or (vf_q and (7 downto 0 => vf_rr)) or (um_q and (7 downto 0 => um_rr));
  ftype <= "01" when en_vf = '1' else "10" when (en_um = '1' and cart_map(0) = '0') else "00";

  fl_rst   <= pwr_clr or not btn_rst_n or um_soft;      -- the UltiMem's own reset (register 0 b6) resets the chip as VICE's vic_um_reset does
  fl_ev_rd <= cena and bus_wr_n and f_acc and f_fl;
  fl_ev_wr <= cena and not bus_wr_n and f_acc and f_fl;
  flash : entity work.vc20_flash
    generic map (SPEEDUP => SPEEDUP)
    port map (clk => clk, cena => cena, rst => fl_rst, ftype => ftype, ev_rd => fl_ev_rd, ev_wr => fl_ev_wr, a => f_a(22 downto 0), d => bus_data,
              ovr => fl_ovr, ovr_q => fl_ovr_q, sub3 => fl_sub3, prog_now => fl_prog_now, prog_ok => fl_prog_ok,
              fl_go => fl_go, fl_line => fl_line, fl_cnt => fl_cnt, fl_busy => fl_busy_in, fl_done => fl_done,
              mk_go => mk_go, mk_piece => mk_piece, mk_cnt => mk_cnt, busy => fl_busy_s);
  flash_busy <= fl_busy_s or clr_pend or clr_act or cm_wbusy;
  -- the end of a fill: the cache is emptied at once, and the chip (or the RAM clear) is not done before that has been done, so that no read after the
  -- erase finds a line from before it
  process (clk)
  begin
    if rising_edge(clk) then fb_prev <= fill_busy; end if;
  end process;
  fill_end   <= fb_prev and not fill_busy;
  fl_busy_in <= fill_busy or fill_end or not cm_idle;
  dirty : entity work.vc20_dirty
    port map (clk => clk, clr => pwr_clr, mk_go => mk_go, mk_piece => mk_piece, mk_cnt => mk_cnt, idx => dirty_idx, cmd_tgl => dirty_cmd, any_tgl => dirty_any_clr,
              res => dirty_res, ack_tgl => dirty_ack, any_q => dirty_any);

  -- the cartridge's RAM is cleared at a power cycle and when a cartridge is put in (VICE fills it with a pattern; here it is zero): in the background, the machine held
  process (clk)
  begin
    if rising_edge(clk) then
      en_q <= cart_en;
      clr_go <= '0';
      if (pwr_clr = '1' or (cart_en = '1' and en_q = '0')) and is_fc = '1' then clr_pend <= '1'; end if;
      if clr_pend = '1' and fill_busy = '0' and fl_busy_s = '0' and fl_go = '0' and clr_go = '0' and clr_act = '0' then
        clr_pend <= '0'; clr_act <= '1'; clr_go <= '1';
        if en_vf = '1' then clr_line <= to_unsigned(16#40000#, 20); clr_cnt <= to_unsigned(2048, 20);
        elsif en_fe = '1' then clr_line <= to_unsigned(16#8000#, 20); clr_cnt <= to_unsigned(32768, 20);
        else
          clr_line <= to_unsigned(16#80000#, 20);
          if cart_map(0) = '1' then clr_cnt <= to_unsigned(32768, 20); else clr_cnt <= to_unsigned(65536, 20); end if;
        end if;
      end if;
      if fl_done = '1' then clr_act <= '0'; end if;
    end if;
  end process;
  clr_hold <= clr_pend or clr_act;
  fill_go   <= fl_go or clr_go;
  fill_line <= fl_line when fl_go = '1' else clr_line;
  fill_cnt  <= fl_cnt when fl_go = '1' else clr_cnt;
  fill_val  <= x"FF" when fl_go = '1' else x"00";
  cm_inval  <= pwr_clr or fill_end;

  -- the common DDR2 side: the type's image address (the modules are enabled one at a time, so the addresses are or-ed)
  img_rd   <= (mc_rom and is_mega) or plain_rom or bb_rom or rb_rom or mm_rom or se_rom or ma_rom or wn_rom;
  img_addr <= mc_addr when is_mega = '1' else plain_addr when is_plain = '1' else
              gate(bb_addr, en_bb) or gate(rb_addr, en_rb) or gate(mm_addr, en_mm) or gate(se_addr, en_se) or gate(ma_addr, en_ma) or gate(wn_addr, en_wn);
  ram3k    <= se_ram or ma_ram;

  -- a flash cartridge's access needs the memory unless the chip answers from its status (a read) or the write is a command and not a byte (a flash write outside a program)
  f_rd     <= f_acc and ((bus_wr_n and not (f_fl and fl_ovr)) or (not bus_wr_n and (not f_fl or fl_prog_now)));
  lk_addr  <= x"000003" when (f_fl and fl_sub3 and bus_wr_n) = '1' else f_a;
  cm_rd    <= img_rd or f_rd;
  cm_addr  <= "000" & img_addr when f_acc = '0' else lk_addr;
  cm_wr    <= cena and not bus_wr_n and f_acc and (not f_fl or fl_prog_now);

  mem : entity work.vc20_cartmem
    port map (clk => clk, inval => cm_inval, rd => cm_rd, addr => cm_addr, dout => cm_byte, hold => cm_hold, idle => cm_idle, wbusy => cm_wbusy,
              wr => cm_wr, wdata => bus_data, wprog => f_fl, prog_ok => fl_prog_ok,
              fill_go => fill_go, fill_line => fill_line, fill_cnt => fill_cnt, fill_val => fill_val, fill_busy => fill_busy,
              st_miss => st_miss, st_hold => st_hold,
              ui_clk => ui_clk, ui_rst => ui_rst, c_addr => c_addr, c_cmd => c_cmd, c_en => c_en, c_rdy => c_rdy,
              c_rd_data => c_rd_data, c_rd_valid => c_rd_valid, c_wdf_data => c_wdf_data, c_wdf_mask => c_wdf_mask, c_wdf_wren => c_wdf_wren);

  rom      <= img_rd or (f_acc and bus_wr_n) or f_rr;
  rom_byte <= f_q when f_rr = '1' else fl_ovr_q when (f_acc and f_fl and fl_ovr and bus_wr_n) = '1' else cm_byte;
  ram      <= mc_ram and is_mega;
  ramwr    <= mc_ramwr and is_mega;
  nv       <= mc_nv and is_mega;
  soft_reset <= (mc_soft and is_mega) or bb_soft or um_soft;
  hold     <= cm_hold or clr_hold;

  -- the bench's watch: the machine is never held for 20 ms (the longest honest hold is a 1 MB clear of the RAM, about 5 ms)
  -- synthesis translate_off
  process (clk)
    variable n : integer := 0;
  begin
    if rising_edge(clk) then
      if cm_hold = '1' or clr_hold = '1' then n := n + 1; else n := 0; end if;
      assert n /= 1300000 report "FAIL: the machine has been held for 20 ms (cache " & std_logic'image(cm_hold) & ", clear " & std_logic'image(clr_pend) & std_logic'image(clr_act) & ", chip " & std_logic'image(fl_busy_s) &
                                  ", fill " & std_logic'image(fill_busy) & ", idle " & std_logic'image(cm_idle) & ", posted " & std_logic'image(cm_wbusy) & ")" severity error;
    end if;
  end process;
  -- synthesis translate_on
end architecture;
