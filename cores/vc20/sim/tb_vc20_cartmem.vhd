-- T350 S11, S12: the cache of the cartridge's memory (vc20_cartmem) on its own, as hard as the machine cannot: cycles of 3 to 10 clocks instead of 28 (the address
-- is taken, the machine's enable comes when `hold` is low, and in that clock `wr` is the machine's enable and the byte is read or written), reads, writes and programs
-- (old AND new) of single bytes in 48 lines that collide in the cache, the DDR2 with random answers (a read after 50 to 870 ns, c_rdy off in stretches), the cache emptied
-- at random times (`inval`), a fill of lines in the background that the reads keep away from until it has ended and the cache has been emptied (the way vc20_cart does it).
-- Every byte read is the byte of the model; a program says whether the byte took the value; at the end the DDR2 holds what the model holds. Fails on a hold that does
-- not end, a read that is wrong, a program answer that is wrong, and a DDR2 that differs.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity tb_vc20_cartmem is
  generic (EN_FILL : boolean := true; EN_INVAL : boolean := true; EN_WR : boolean := true);
end entity;

architecture sim of tb_vc20_cartmem is
  signal clk, ui_clk : std_logic := '0';
  signal ui_rst : std_logic := '1';
  signal done : boolean := false;
  signal inval, rd, wr, wprog, prog_ok, hold, idle, wbusy, fill_go, fill_busy, en_raw, wrk : std_logic := '0';
  signal addr : std_logic_vector(23 downto 0) := (others => '0');
  signal dout, wdata, fill_val : std_logic_vector(7 downto 0) := (others => '0');
  signal fill_line, fill_cnt : unsigned(19 downto 0) := (others => '0');
  signal c_addr : std_logic_vector(26 downto 0);
  signal c_cmd : std_logic_vector(2 downto 0);
  signal c_en, c_rdy : std_logic;
  signal ok_s : std_logic := '1';
  signal c_rd_data : std_logic_vector(127 downto 0) := (others => '0');
  signal c_rd_valid : std_logic := '0';
  signal c_wdf_data : std_logic_vector(127 downto 0);
  signal c_wdf_mask : std_logic_vector(15 downto 0);
  signal c_wdf_wren : std_logic;
  signal chk_req, chk_done : std_logic := '0';
  signal chk_bad, ddr_errors : integer := 0;
  type mem_t is array (0 to 2 ** 20 - 1) of integer range 0 to 255;
  type mem_p is access mem_t;
  shared variable exp : mem_p;
  shared variable pool : mem_p;                      -- 1 where a byte of the pool (to be compared at the end)
begin
  clk <= not clk after 15.859 ns when not done;
  ui_clk <= not ui_clk after 6.667 ns when not done;
  ui_rst <= '0' after 200 ns;
  c_rdy <= c_en and ok_s;

  dut : entity work.vc20_cartmem
    generic map (BASE => x"00000000")
    port map (clk => clk, inval => inval, rd => rd, addr => addr, dout => dout, hold => hold, idle => idle, wbusy => wbusy, wr => wr, wdata => wdata, wprog => wprog,
              prog_ok => prog_ok, fill_go => fill_go, fill_line => fill_line, fill_cnt => fill_cnt, fill_val => fill_val, fill_busy => fill_busy,
              st_miss => open, st_hold => open, ui_clk => ui_clk, ui_rst => ui_rst, c_addr => c_addr, c_cmd => c_cmd, c_en => c_en, c_rdy => c_rdy,
              c_rd_data => c_rd_data, c_rd_valid => c_rd_valid, c_wdf_data => c_wdf_data, c_wdf_mask => c_wdf_mask, c_wdf_wren => c_wdf_wren);

  ddr : process (ui_clk)
    variable mem : mem_p;
    variable inited : boolean := false;
    variable lf : unsigned(31 downto 0) := x"1234ABCD";
    variable stall, cnt, waited, base, bad : integer := 0;
    variable rd_busy : boolean := false;
    variable line : std_logic_vector(127 downto 0);
    variable seen_chk : std_logic := '0';
  begin
    if rising_edge(ui_clk) then
      if not inited then
        mem := new mem_t;
        for o in 0 to 2 ** 20 - 1 loop mem(o) := (o * 7 + (o / 256) * 13 + 5) mod 251; end loop;
        exp := new mem_t; pool := new mem_t;
        for o in 0 to 2 ** 20 - 1 loop exp(o) := mem(o); pool(o) := 0; end loop;
        inited := true;
      end if;
      c_rd_valid <= '0';
      if c_en = '1' and c_rdy = '1' then
        base := to_integer(unsigned(c_addr)) * 2;
        if (base mod 16) /= 0 or base >= 2 ** 20 or (c_cmd = "000" and c_wdf_wren = '0') or (c_cmd = "001" and c_wdf_wren = '1') or (c_cmd /= "000" and c_cmd /= "001") then
          report "FAIL DDR2: a malformed access at " & integer'image(base) severity error; ddr_errors <= ddr_errors + 1;
        elsif c_cmd = "000" then
          for k in 0 to 15 loop
            if c_wdf_mask(k) = '0' then mem(base + k) := to_integer(unsigned(c_wdf_data(8 * k + 7 downto 8 * k))); end if;
          end loop;
        else
          if rd_busy then report "FAIL DDR2: a read taken while another is open" severity error; ddr_errors <= ddr_errors + 1; end if;
          for k in 0 to 15 loop line(8 * k + 7 downto 8 * k) := std_logic_vector(to_unsigned(mem(base + k), 8)); end loop;
          rd_busy := true; waited := 0;
          lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
          case to_integer(lf(3 downto 0)) is
            when 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 => cnt := 8 + to_integer(lf(8 downto 4)) / 2;
            when 10 | 11 | 12 | 13 | 14 => cnt := 40 + to_integer(lf(9 downto 4));
            when others => cnt := 100 + to_integer(lf(9 downto 4)) / 2;
          end case;
        end if;
      elsif rd_busy then
        waited := waited + 1;
        if waited >= cnt then c_rd_data <= line; c_rd_valid <= '1'; rd_busy := false; end if;
      end if;
      lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
      if stall > 0 then stall := stall - 1; ok_s <= '0';
      elsif lf(7 downto 0) < 8 then stall := to_integer(lf(12 downto 8)); ok_s <= '0';
      else ok_s <= lf(2) or lf(5) or lf(9); end if;
      if chk_req /= seen_chk then
        seen_chk := chk_req; bad := 0;
        for o in 0 to 2 ** 20 - 1 loop
          if pool(o) = 1 and mem(o) /= exp(o) then
            if bad < 6 then report "FAIL DDR2 content at " & integer'image(o) & ": " & integer'image(mem(o)) & " expected " & integer'image(exp(o)) severity error; end if;
            bad := bad + 1;
          end if;
        end loop;
        chk_bad <= bad; chk_done <= chk_req;
      end if;
    end if;
  end process;

  stim : process
    variable lf : unsigned(31 downto 0) := x"0F1E2D3C";
    impure function rnd (m : integer) return integer is
    begin
      lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
      lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
      lf := lf(30 downto 0) & (lf(31) xor lf(21) xor lf(1) xor lf(0));
      return to_integer(lf(23 downto 0)) mod m;
    end function;
    type pool_t is array (0 to 47) of integer;
    variable lines : pool_t;
    variable his : integer_vector(0 to 7) := (0, 1, 16#11#, 16#22#, 16#5A#, 16#A5#, 16#3C#, 16#FF#);
    variable los : integer_vector(0 to 5) := (0, 1, 7, 16#55#, 16#A5#, 255);
    variable fails, n, held, a, kind, len, oldv, nv, fl_lo, fl_cnt_v : integer := 0;
    variable fill_on, ok_end : boolean := false;
    variable fval : integer := 0;
    variable cyc_n : integer := 0;
    variable reads, writes, progs, fills, invals : integer := 0;
  begin
    wait for 400 ns;
    for i in 0 to 47 loop lines(i) := his(i / 6) * 4096 + los(i mod 6) * 16; end loop;
    wait for 100 ns;
    for i in 0 to 47 loop for k in 0 to 15 loop pool(lines(i) + k) := 1; end loop; end loop;
    for it in 0 to 6000 loop
      -- the background fill: a range of lines of the pool's first line, the reads keep away until it is done and the cache is empty
      if EN_FILL and not fill_on and rnd(40) = 0 then
        fl_lo := lines(rnd(48)) / 16; fl_cnt_v := 1 + rnd(5);
        wait until rising_edge(clk);
        fill_line <= to_unsigned(fl_lo, 20); fill_cnt <= to_unsigned(fl_cnt_v, 20); fval := rnd(256); fill_val <= std_logic_vector(to_unsigned(fval, 8)); fill_go <= '1';
        wait until rising_edge(clk);
        fill_go <= '0'; fill_on := true; fills := fills + 1;
        n := 0; while fill_busy = '0' and n < 50 loop wait until rising_edge(clk); n := n + 1; end loop;
      end if;
      if fill_on and fill_busy = '0' then                -- ended: empty the cache, then the range is ours again
        wait until rising_edge(clk); inval <= '1'; wait until rising_edge(clk); inval <= '0';
        wait until rising_edge(clk);
        n := 0; while idle = '0' and n < 2000 loop wait until rising_edge(clk); n := n + 1; end loop;
        for o in fl_lo * 16 to (fl_lo + fl_cnt_v) * 16 - 1 loop exp(o) := fval; end loop;
        fill_on := false;
      end if;
      if EN_INVAL and rnd(60) = 0 then                   -- the cache emptied at any time
        wait until rising_edge(clk); inval <= '1'; wait until rising_edge(clk); inval <= '0'; invals := invals + 1;
      end if;
      -- a cycle: an address not in the fill, a kind (read, write, program), 3 to 10 clocks, ended by the machine's enable when hold is low
      loop
        a := lines(rnd(48)) + rnd(16);
        exit when not (fill_on and a / 16 >= fl_lo and a / 16 < fl_lo + fl_cnt_v);
      end loop;
      case rnd(8) is
        when 0 | 1 | 2 | 3 => kind := 0;
        when 4 | 5 => kind := 1;
        when others => kind := 2;
      end case;
      if not EN_WR then kind := 0; end if;
      len := 3 + rnd(8);
      nv := rnd(256);
      oldv := exp(a);
      wait until rising_edge(clk);
      rd <= '1'; addr <= std_logic_vector(to_unsigned(a, 24)); wdata <= std_logic_vector(to_unsigned(nv, 8)); wprog <= '1' when kind = 2 else '0';
      wrk <= '1' when kind /= 0 else '0';
      en_raw <= '0';
      for i in 1 to len loop wait until rising_edge(clk); end loop;
      en_raw <= '1';
      held := 0;
      -- the clock of the machine's enable: wr (a write) is en_raw and not hold, the byte is read in the same clock
      wait until rising_edge(clk);
      while hold = '1' loop
        held := held + 1;
        if held > 20000 then
          report "FAIL: hold does not end" severity error; fails := fails + 1; exit;
        end if;
        wait until rising_edge(clk);
      end loop;
      -- the edge above is the one of the cycle's end: what the DUT saw before it is dout, hold = 0, wr as the process below drove it
      en_raw <= '0';
      if kind = 0 then
        if to_integer(unsigned(dout)) /= oldv then
          report "FAIL: read of " & integer'image(a) & " (line " & integer'image(a / 16) & ") gives " & integer'image(to_integer(unsigned(dout))) & ", model " & integer'image(oldv) &
                 ", fill " & boolean'image(fill_on) & " lines " & integer'image(fl_lo) & " + " & integer'image(fl_cnt_v) & " value " & integer'image(fval) & ", cycle " & integer'image(it) severity error; fails := fails + 1;
        end if;
        reads := reads + 1;
      elsif kind = 1 then
        exp(a) := nv; writes := writes + 1;
      else
        if (prog_ok = '1') /= (std_logic_vector(unsigned(to_unsigned(oldv, 8) and to_unsigned(nv, 8))) = std_logic_vector(to_unsigned(nv, 8))) then
          report "FAIL: program answer at " & integer'image(a) severity error; fails := fails + 1;
        end if;
        exp(a) := to_integer(to_unsigned(oldv, 8) and to_unsigned(nv, 8)); progs := progs + 1;
      end if;
      if rnd(5) = 0 then
        rd <= '0'; wrk <= '0';
        wait until rising_edge(clk);
      end if;
    end loop;
    wait until rising_edge(clk); rd <= '0';
    n := 0; while (wbusy = '1' or fill_busy = '1' or idle = '0') and n < 100000 loop wait until rising_edge(clk); n := n + 1; end loop;
    wait for 5 us;
    chk_req <= not chk_req;
    wait until chk_done = chk_req;
    if chk_bad /= 0 then report "FAIL: the DDR2 differs from the model" severity error; fails := fails + 1; end if;
    if ddr_errors /= 0 then fails := fails + 1; end if;
    report "ok   " & integer'image(reads) & " reads, " & integer'image(writes) & " writes, " & integer'image(progs) & " programs, " & integer'image(fills) & " fills, " & integer'image(invals) & " extra empties of the cache";
    if fails = 0 then report "PASS tb_vc20_cartmem"; else report "FAILED tb_vc20_cartmem: " & integer'image(fails) severity error; end if;
    done <= true;
    wait;
  end process;

  -- the machine's enable in the clock the bench says (en_raw) and hold is low: the write strobe
  wr <= en_raw and not hold and wrk;
end architecture;
